using System.Diagnostics;
using System.Globalization;
using System.Net;
using NLog;
using NLog.Layouts;
using ZamboniDedicated;

namespace ZamboniSynth;

// Synthetic relay load: M matches of N fake players sending inputs at 30 Hz, reporting the
// tick intervals the clients saw. See README.md.
internal static class Program
{
    private const double TickPeriodMs = 1000.0 / 30;
    private const int StartTimeoutMs = 30000;

    private static int Main(string[] args)
    {
        var opts = new Dictionary<string, string>();
        for (int i = 0; i < args.Length; i++)
        {
            if (!args[i].StartsWith("--")) return Usage($"unexpected '{args[i]}'");
            string key = args[i][2..];
            opts[key] = key == "host" ? "true" : i + 1 < args.Length ? args[++i] : "";
        }
        int Int(string key, int fallback) => opts.TryGetValue(key, out var v) ? int.Parse(v, CultureInfo.InvariantCulture) : fallback;
        int matches = Int("matches", 1), players = Int("players", 4), seconds = Int("seconds", 30);
        int relayPort = Int("relay-port", 6767), clientPort = Int("client-port", 40000);
        var relayIp = IPAddress.Parse(opts.GetValueOrDefault("relay-ip", "127.0.0.1"));
        bool host = opts.ContainsKey("host");
        string outDir = opts.GetValueOrDefault("out", "synth-out");
        (int Match, int Slot)? desync = opts.TryGetValue("desync", out var d) && d.Split(':') is [var m, var s]
            ? (int.Parse(m, CultureInfo.InvariantCulture), int.Parse(s, CultureInfo.InvariantCulture)) : null;
        if (players is < 2 or > 12 || matches < 1) return Usage("2-12 players, at least one match");

        Directory.CreateDirectory(outDir);
        var layout = new SimpleLayout("[${longdate}][${logger:shortName=true}][${level:uppercase=true}]: ${message:withexception=true}");
        LogManager.Setup().LoadConfiguration(b =>
        {
            b.ForLogger().FilterMinLevel(LogLevel.Info).WriteToFile(Path.GetFullPath(Path.Combine(outDir, "relay.log")), layout);
            b.ForLogger().FilterMinLevel(LogLevel.Warn).WriteToConsole(layout);
        });

        var relays = new List<Dedicated>();
        if (host)
        {
            for (int i = 0; i < matches; i++)
            {
                var relay = new Dedicated(30, players, relayPort + i, standalone: true);
                relay.Start();
                relays.Add(relay);
            }
        }

        var clock = Stopwatch.StartNew();
        var clients = new List<SynthClient>();
        for (int i = 0; i < matches; i++)
            for (int k = 0; k < players; k++)
                clients.Add(new SynthClient(i, k, players, new IPEndPoint(relayIp, relayPort + i), clientPort + i * players + k,
                    clock, desync == (i, k)));

        Console.WriteLine($"[synth] {matches} match(es) x {players} players, relays {relayIp}:{relayPort}..{relayPort + matches - 1}" +
                          $"{(host ? " (in this process)" : "")}, clients from port {clientPort}, {seconds} s of play");
        long startedAtMs = -1;
        double deadline = clock.Elapsed.TotalMilliseconds;
        while (true)
        {
            foreach (var c in clients) c.Step();
            long now = clock.ElapsedMilliseconds;
            if (startedAtMs < 0 && (clients.All(c => c.MatchStarted) || now > StartTimeoutMs)) startedAtMs = now;
            if (startedAtMs >= 0 && now - startedAtMs >= seconds * 1000L) break;

            // Windows sleeps in ~15 ms steps: sleep while there is room, then spin. After a stall,
            // pick up the schedule from now instead of bursting the missed inputs.
            deadline += TickPeriodMs;
            if (clock.Elapsed.TotalMilliseconds > deadline) deadline = clock.Elapsed.TotalMilliseconds;
            while (deadline - clock.Elapsed.TotalMilliseconds > 16) Thread.Sleep(1);
            while (clock.Elapsed.TotalMilliseconds < deadline) Thread.SpinWait(50);
        }

        foreach (var c in clients) c.Close();
        foreach (var relay in relays) relay.Stop();
        Thread.Sleep(500);
        LogManager.Shutdown();
        return Report(clients, matches, outDir);
    }

    private static int Report(List<SynthClient> clients, int matches, string outDir)
    {
        var lines = new List<string>();
        void Line(string text)
        {
            Console.WriteLine(text);
            lines.Add(text);
        }
        string Stats(IEnumerable<SynthClient> group)
        {
            var all = group.SelectMany(c => c.TickIntervalsMs).Order().ToList();
            if (all.Count == 0) return "no ticks";
            return $"intervals {all.Count}, p50 {Pct(all, 0.50):F1} ms, p99 {Pct(all, 0.99):F1} ms, max {all[^1]:F1} ms, " +
                   $"back-to-back (<5 ms) {all.Count(x => x < 5)}";
        }

        for (int i = 0; i < matches; i++)
        {
            var group = clients.Where(c => c.Match == i).ToList();
            Line($"match {i}: {(group.All(c => c.MatchStarted) ? "started" : "NOT STARTED")}, {Stats(group)}, " +
                 $"resend requests sent {group.Sum(c => c.ResendRequestsSent)}, duplicates {group.Sum(c => c.Duplicates)}");
        }
        int started = Enumerable.Range(0, matches).Count(i => clients.Where(c => c.Match == i).All(c => c.MatchStarted));
        Line($"all: {started}/{matches} matches started, {Stats(clients)}");

        File.WriteAllLines(Path.Combine(outDir, "synth.txt"), lines);
        File.WriteAllLines(Path.Combine(outDir, "clients.csv"),
            new[] { "match,slot,port,started,ticks,p50_ms,p99_ms,max_ms,resend_requests_sent,resend_requests_received,retransmits,duplicates" }
                .Concat(clients.Select(c =>
                {
                    var x = c.TickIntervalsMs.Order().ToList();
                    string F(double v) => v.ToString("F2", CultureInfo.InvariantCulture);
                    return $"{c.Match},{c.Slot},{c.LocalPort},{c.MatchStarted},{c.Ticks}," +
                           $"{(x.Count > 0 ? $"{F(Pct(x, 0.5))},{F(Pct(x, 0.99))},{F(x[^1])}" : ",,")}," +
                           $"{c.ResendRequestsSent},{c.ResendRequestsReceived},{c.Retransmits},{c.Duplicates}";
                })));
        return started == matches ? 0 : 1;
    }

    // Nearest-rank percentile of a sorted list.
    private static double Pct(List<double> sorted, double p) => sorted[Math.Max(0, (int)Math.Ceiling(p * sorted.Count) - 1)];

    private static int Usage(string why)
    {
        Console.WriteLine($"ERROR: {why}\nZamboniSynth [--host] [--matches M] [--players N] [--seconds S] [--relay-ip IP] " +
                          "[--relay-port P] [--client-port C] [--out DIR] [--desync MATCH:SLOT]");
        return 2;
    }
}
