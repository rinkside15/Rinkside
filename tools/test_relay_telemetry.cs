using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Text.Json;
using ZamboniDedicated;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;
using ZamboniDedicated.Telemetry;

// Relay telemetry and the tick log: the stats on their own, then a relay on loopback driven by
// two fake games, checked against the telemetry contract and the tick log layout.
internal static class RelayTelemetryTests
{
    private static int _failures;

    private static void Check(bool ok, string what)
    {
        if (!ok) { _failures++; Console.WriteLine("FAIL " + what); }
        else Console.WriteLine("ok   " + what);
    }

    private static int Main()
    {
        PlayerStatsCounts();
        TickStatsAndLeave();
        SinkBatchesAndDrops();
        TickLogRetention();
        UploaderHttp().GetAwaiter().GetResult();
        RelayEndToEnd();
        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
    }

    private static void PlayerStatsCounts()
    {
        var s = new PlayerStats();
        foreach (var rtt in new double[] { 40, 50, 45, 60, 20000 }) s.Rtt(rtt);
        foreach (var t in new double[] { 0, 30, 400, 430, 1000 }) s.Arrival(t);
        for (int i = 1; i <= 20; i++) s.Input(-i, i % 5);
        s.Counters(3, 2, 7, 9);
        s.Counters(1, 0, 1, 1);
        s.CatchUp();
        s.EndpointChange();
        var f = s.Take(10);
        Check((double)f["rtt_ms"]! == 45, "rtt is the median, out-of-range samples ignored");
        Check((double)f["jitter_ms"]! == Math.Round((10 + 5 + 15) / 3.0, 1), "jitter is the mean change between samples");
        Check((double)f["uplink_gap_max_ms"]! == 570 && (int)f["silences"]! == 2, "largest gap and gaps of 300 ms or more");
        Check((double)f["arrival_offset_ms_p50"]! == -11 && (double)f["arrival_offset_ms_p95"]! == -2, "arrival offset percentiles");
        Check((int)f["backlog_max"]! == 4 && (int)f["empty_ticks"]! == 4 && (int)f["folds"]! == 2 &&
              (int)f["resend_requests"]! == 8 && (int)f["retransmits"]! == 10, "counters add up");
        Check((int)f["catchup_ticks_caused"]! == 1 && (int)f["endpoint_changes"]! == 1, "catch-up and endpoint counts");
        var next = s.Take(10);
        var flood = new PlayerStats();
        for (int i = 0; i < 100000; i++) { flood.Rtt(30 + i % 7); flood.Input(i, 1); }
        Check(flood.Take(10)["rtt_ms"] is not null, "a flood of samples is capped and still measures");
        Check(next["rtt_ms"] is null && next["arrival_offset_ms_p50"] is null && (int)next["resend_requests"]! == 0,
              "a new interval starts empty; what wasn't measured is null (left out of the line)");
    }

    private static void TickStatsAndLeave()
    {
        var lines = new List<string>();
        var t = new RelayTelemetry(77, 1000.0 / 30, lines.Add);
        double now = 0;
        t.Tick(now);
        for (int i = 1; i < 250; i++)
        {
            now += i == 150 ? 200 : i == 151 ? 0.5 : 1000.0 / 30;
            t.Tick(now);
        }
        t.Player(3).Rtt(30);
        Check(lines.Count == 0, "nothing goes out before the interval");
        now += RelayTelemetry.IntervalMs;
        t.Tick(now);
        var ticks = lines.Select(Parse).Single(l => l.GetProperty("kind").GetString() == "ticks");
        Check(ticks.GetProperty("ticks").GetInt32() == 250, "every tick interval counted");
        Check(ticks.GetProperty("interval_ms_max").GetDouble() == RelayTelemetry.IntervalMs, "the longest interval is the max");
        Check(ticks.GetProperty("interval_ms_p50").GetDouble() == 33.33, "the usual interval is the median");
        Check(ticks.GetProperty("back_to_back").GetInt32() == 1, "a tick run right after a late one is back to back");
        var player = lines.Select(Parse).Single(l => l.GetProperty("kind").GetString() == "player");
        Check(player.GetProperty("slot").GetInt32() == 3 && player.GetProperty("rtt_ms").GetDouble() == 30, "a player line per player");
        CheckContract(lines);

        lines.Clear();
        t.Player(3).Rtt(31);
        t.Player(3).Counters(0, 0, 0, 4);
        t.Left(3, now + 1000, "stalled");
        t.Event("kick", 4, "lagging");
        t.End(now + 2000);
        var parsed = lines.Select(Parse).ToList();
        Check(parsed[0].GetProperty("retransmits").GetInt32() == 4, "counters added just before the leave are in its player line");
        Check(parsed[0].GetProperty("kind").GetString() == "player" && parsed[0].GetProperty("interval_s").GetDouble() == 1,
              "a leaving player's part interval goes out at once");
        Check(parsed[1].GetProperty("event").GetString() == "leave" && parsed[1].GetProperty("reason").GetString() == "stalled", "leave with its reason");
        Check(parsed[^1].GetProperty("event").GetString() == "end" && !parsed.Skip(3).Any(l => l.GetProperty("kind").GetString() == "player"),
              "the end; a player who left is not reported again");
        CheckContract(lines);
    }

    private static void SinkBatchesAndDrops()
    {
        TelemetrySink.Enabled = false;
        TelemetrySink.Post("{}");
        Check(TelemetrySink.TakeBatch() is null, "nothing is queued while off");
        TelemetrySink.Enabled = true;
        var line = new string('x', 1000);
        for (int i = 0; i < 600; i++) TelemetrySink.Post(line);
        var first = TelemetrySink.TakeBatch()!;
        Check(System.Text.Encoding.UTF8.GetByteCount(first) <= TelemetrySink.MaxBatchBytes && first.EndsWith('\n'), "a batch stays within 256 KB");
        int taken = first.Count(c => c == '\n');
        while (TelemetrySink.TakeBatch() is { } more) taken += more.Count(c => c == '\n');
        Check(taken == 600, "every line goes out in some batch");
        long before = TelemetrySink.Dropped;
        for (int i = 0; i < TelemetrySink.MaxQueued + 5; i++) TelemetrySink.Post("{}");
        Check(TelemetrySink.Dropped - before == 5, "past the cap lines are dropped and counted");
        TelemetrySink.DropQueued();
        Check(TelemetrySink.TakeBatch() is null && TelemetrySink.Dropped - before == TelemetrySink.MaxQueued + 5, "an unreachable match server drops the queue");
        TelemetrySink.Enabled = false;
    }

    private static void TickLogRetention()
    {
        var dir = Path.Combine(Path.GetTempPath(), "rinkside-ticklog-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        var old = Path.Combine(dir, "tick-1-20000101-000000-1.jsonl");
        var other = Path.Combine(dir, "notes.txt");
        File.WriteAllText(old, "");
        File.WriteAllText(other, "");
        File.SetLastWriteTimeUtc(old, DateTime.UtcNow.AddDays(-15));
        File.SetLastWriteTimeUtc(other, DateTime.UtcNow.AddDays(-15));
        var clock = Stopwatch.StartNew();
        var log = new TickLog(dir, 14, 5, 17600, 2, 30, clock);
        log.Tick(1, false, 2, new[] { new TickLog.Entry(0, 2, 1, new byte[] { 1, 2 }) });
        log.Close();
        // A managed relay exits as soon as it has stopped, which kills the writer thread.
        Check(File.Exists(log.Path) && File.ReadAllLines(log.Path).LastOrDefault()?.Contains("\"k\":\"end\"") == true,
              "Close returns with the end line on disk");
        log.Write(new { k = "late" });
        var lines = WaitForEnd(log.Path);
        Check(!File.Exists(old) && File.Exists(other), "logs past retention are deleted, nothing else");
        Check(lines.Count == 3 && lines[1].GetProperty("e")[0].GetProperty("p").GetString() == "AQI=", "setup, tick (payload base64), end");
        Check(log.Dropped == 1 && lines[2].GetProperty("dropped").GetInt32() == 0, "a line after the end is dropped and counted");
        Directory.Delete(dir, true);

        // Zero days must not wipe other matches' logs.
        Directory.CreateDirectory(dir);
        var fresh = Path.Combine(dir, "tick-9-20000101-000000-1.jsonl");
        File.WriteAllText(fresh, "");
        var zero = new TickLog(dir, 0, 6, 17600, 2, 30, clock);
        zero.Close();
        WaitForEnd(zero.Path);
        Check(File.Exists(fresh), "retention of 0 days keeps recent logs");
        Directory.Delete(dir, true);
    }

    // The uploader against an HttpListener on loopback: path, header, content type and body; a 500
    // and a refused connection drop the queue, an odd answer body doesn't, the next send recovers.
    private static async Task UploaderHttp()
    {
        int port;
        using (var probe = new TcpListener(IPAddress.Loopback, 0)) { probe.Start(); port = ((IPEndPoint)probe.LocalEndpoint).Port; }
        string prefix = $"http://127.0.0.1:{port}/";
        var listener = new HttpListener();
        listener.Prefixes.Add(prefix);
        listener.Start();
        var seen = new List<(string Path, string? Key, string? Type, string Body)>();
        string answer = "{\"accepted\": 2, \"rejected\": 0}";
        int status = 200;
        var serving = Task.Run(() =>
        {
            while (listener.IsListening)
            {
                HttpListenerContext c;
                try { c = listener.GetContext(); } catch { return; }
                seen.Add((c.Request.Url!.AbsolutePath, c.Request.Headers["X-Server-Key"], c.Request.ContentType, new StreamReader(c.Request.InputStream).ReadToEnd()));
                c.Response.StatusCode = status;
                c.Response.OutputStream.Write(System.Text.Encoding.UTF8.GetBytes(answer));
                c.Response.Close();
            }
        });
        TelemetrySink.Enabled = true;
        TelemetrySink.DropQueued();
        using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(5) };
        var up = new TelemetryUploader(prefix + "api/server/telemetry", "KEY_X", http);
        TelemetrySink.Post("{\"a\":1}");
        TelemetrySink.Post("{\"a\":2}");
        await up.Flush();
        Check(seen.Count == 1 && seen[0].Path == "/api/server/telemetry" && seen[0].Key == "KEY_X" &&
              seen[0].Type!.StartsWith("application/x-ndjson") && seen[0].Body == "{\"a\":1}\n{\"a\":2}\n", "uploader: POST path, X-Server-Key, NDJSON type and body lines");
        answer = "not json"; TelemetrySink.Post("{}");
        long before = TelemetrySink.Dropped;
        await up.Flush();
        Check(seen.Count == 2 && TelemetrySink.Dropped == before, "uploader: a non-JSON answer to a 200 is still a success");
        status = 500; TelemetrySink.Post("{}"); TelemetrySink.Post("{}");
        await up.Flush();
        Check(TelemetrySink.TakeBatch() is null && TelemetrySink.Dropped - before == 2, "uploader: a 500 drops the queue");
        status = 200; answer = "{\"accepted\": 1, \"rejected\": \"x\"}"; TelemetrySink.Post("{}");
        await up.Flush();
        Check(seen.Count == 4 && TelemetrySink.TakeBatch() is null, "uploader: recovers on the next send");
        listener.Stop();
        await serving;
        TelemetrySink.Post("{}");
        before = TelemetrySink.Dropped;
        await up.Flush();
        Check(TelemetrySink.TakeBatch() is null && TelemetrySink.Dropped - before == 1, "uploader: a refused connection drops the queue");
        TelemetrySink.Enabled = false;
    }

    // Two fake games on loopback (127.0.0.1 and 127.0.0.2), a stray port on the second one's address.
    private static void RelayEndToEnd()
    {
        var dir = Path.Combine(Path.GetTempPath(), "rinkside-ticklog-test-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("NHL_DEDICATED_TICKLOG", dir);
        TelemetrySink.Enabled = true;
        while (TelemetrySink.TakeBatch() is not null) { }
        var probe = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        int port = ((IPEndPoint)probe.Client.LocalEndPoint!).Port;
        probe.Close();
        var relay = new Dedicated(30, 2, port, standalone: true, gameId: 4242);
        var stopped = new ManualResetEventSlim();
        relay.Stopped += _ => stopped.Set();
        relay.Start();
        var server = new IPEndPoint(IPAddress.Loopback, port);
        var a = new UdpClient(new IPEndPoint(IPAddress.Parse("127.0.0.1"), 0));
        var b = new UdpClient(new IPEndPoint(IPAddress.Parse("127.0.0.2"), 0));
        void Send(UdpClient c, Packet p) { var bytes = PacketEncoder.Encode(p); c.Send(bytes, bytes.Length, server); }
        uint seqA = 256, seqB = 256;
        Packet Reliable(ref uint seq, ISubPacket sub) => new() { Header = new PacketHeader(0, 0, seq++, ReliableConnection.SequenceMax), SubPackets = [sub] };

        Send(a, new ConnectPacket(11).ToPacket());
        Thread.Sleep(100);
        Send(b, new ConnectPacket(22).ToPacket());
        Thread.Sleep(100);
        var lobby = new LobbyMessageSubPacket();
        lobby.Decode(new byte[] { 0xAB, 0xCD });
        Send(a, Reliable(ref seqA, lobby));
        Send(a, Reliable(ref seqA, new ReadinessSubPacket(true)));
        Send(b, Reliable(ref seqB, new ReadinessSubPacket(true)));
        var input = new PlayerInputSubPacket(InputPayloadKind.Guaranteed, new byte[] { 1, 2, 3 }) { Sync = new SyncBlock(1, 1, 0, 0) };
        for (int i = 0; i < 30; i++)
        {
            Send(a, Reliable(ref seqA, input));
            Send(b, Reliable(ref seqB, input));
            Thread.Sleep(33);
        }
        var stray = new UdpClient(new IPEndPoint(IPAddress.Parse("127.0.0.2"), 0));
        uint straySeq = 300;
        Send(stray, Reliable(ref straySeq, input));
        Thread.Sleep(200);
        relay.Stop();
        Check(stopped.Wait(5000), "the relay stops");

        var lines = new List<string>();
        while (TelemetrySink.TakeBatch() is { } body) lines.AddRange(body.Split('\n', StringSplitOptions.RemoveEmptyEntries));
        var parsed = lines.Select(Parse).ToList();
        string Event(JsonElement l) => l.GetProperty("kind").GetString() == "event" ? l.GetProperty("event").GetString()! : "";
        Check(parsed.Count(l => Event(l) == "join") == 2 && parsed.Count(l => Event(l) == "ready") == 2, "join and ready events per player");
        Check(parsed.Any(l => Event(l) == "start" && l.GetProperty("reason").GetString() == "loaded") && Event(parsed[^1]) == "end", "start and end");
        var players = parsed.Where(l => l.GetProperty("kind").GetString() == "player").ToList();
        Check(players.Count == 2 && players.All(p => p.TryGetProperty("rtt_ms", out _) && p.TryGetProperty("arrival_offset_ms_p50", out _)),
              "a player line each, with RTT and arrival offsets");
        var offsets = players.Select(p => p.GetProperty("arrival_offset_ms_p50").GetDouble()).ToList();
        Check(offsets.All(o => o is > -40 and < 40), $"arrival offsets within a tick of the deadline ({string.Join(", ", offsets)})");
        var second = players.Single(p => p.GetProperty("slot").GetInt32() == 1);
        Check(second.GetProperty("endpoint_changes").GetInt32() == 1 && players.Single(p => p.GetProperty("slot").GetInt32() == 0).GetProperty("endpoint_changes").GetInt32() == 0,
              "traffic from a new port on a player's address counts as their endpoint change");
        Check(parsed.Any(l => l.GetProperty("kind").GetString() == "ticks"), "a ticks line");
        Check(parsed.All(l => l.GetProperty("game").GetUInt64() == 4242 && l.GetProperty("src").GetString() == "relay"), "every line names the game");
        Check(!lines.Any(l => l.Contains("127.0.0")), "no address in telemetry");
        CheckContract(lines);

        var tickLog = WaitForEnd(Directory.GetFiles(dir, "tick-4242-*.jsonl").Single());
        var kinds = tickLog.Select(l => l.GetProperty("k").GetString()).ToList();
        Check(kinds[0] == "setup" && kinds[^1] == "end", "tick log: setup first, end last");
        Check(kinds.Count(k => k == "join") == 2 && kinds.Contains("roster") && kinds.Count(k => k == "ready") == 2 && kinds.Contains("start"),
              "tick log: joins, roster updates, ready, start");
        var lobbyLine = tickLog.Single(l => l.GetProperty("k").GetString() == "lobby");
        Check(lobbyLine.GetProperty("slot").GetInt32() == 0 && lobbyLine.GetProperty("n").GetInt32() == 0 && lobbyLine.GetProperty("p").GetString() == "q80=",
              "tick log: lobby message with its sender's slot, order and bytes");
        var ticks = tickLog.Where(l => l.GetProperty("k").GetString() == "tick").ToList();
        Check(ticks.Count >= 20 && ticks.All(t => t.GetProperty("e").GetArrayLength() == 2), $"tick log: ticks as sent, an entry per player ({ticks.Count})");
        Check(ticks.Select(t => t.GetProperty("t").GetDouble()).Zip(ticks.Skip(1).Select(t => t.GetProperty("t").GetDouble())).All(p => p.First <= p.Second),
              "tick log: in time order");
        Environment.SetEnvironmentVariable("NHL_DEDICATED_TICKLOG", null);
        TelemetrySink.Enabled = false;
        a.Close(); b.Close(); stray.Close();
        Directory.Delete(dir, true);
    }

    // The contract: v, src, game, ts, kind on every line; numbers only; nothing outside its fields.
    private static readonly Dictionary<string, string[]> Fields = new()
    {
        ["player"] = ["slot", "interval_s", "rtt_ms", "jitter_ms", "uplink_gap_max_ms", "resend_requests", "retransmits",
                      "arrival_offset_ms_p50", "arrival_offset_ms_p95", "backlog_max", "folds", "empty_ticks",
                      "catchup_ticks_caused", "silences", "endpoint_changes"],
        ["ticks"] = ["interval_s", "ticks", "interval_ms_p50", "interval_ms_p99", "interval_ms_max", "back_to_back"],
        ["event"] = ["event", "slot", "reason", "detail"],
    };
    private static readonly string[] Events = ["join", "leave", "kick", "ready", "start", "end", "syncvote", "topology", "roster_order", "port_alert"];

    private static void CheckContract(List<string> lines)
    {
        bool ok = lines.All(text =>
        {
            var l = Parse(text);
            var kind = l.GetProperty("kind").GetString()!;
            if (l.GetProperty("v").GetInt32() != 1 || l.GetProperty("ts").GetInt64() < 1_600_000_000_000 || !Fields.ContainsKey(kind)) return false;
            foreach (var p in l.EnumerateObject())
            {
                if (p.Name is "v" or "src" or "game" or "ts" or "kind") continue;
                if (!Fields[kind].Contains(p.Name)) return false;
                if (kind != "event" && p.Value.ValueKind != JsonValueKind.Number) return false;
            }
            return kind != "event" || Events.Contains(l.GetProperty("event").GetString());
        });
        Check(ok, $"{lines.Count} line(s) follow the telemetry contract");
    }

    private static JsonElement Parse(string line) => JsonDocument.Parse(line).RootElement;

    private static List<JsonElement> WaitForEnd(string path)
    {
        for (int i = 0; i < 50; i++)
        {
            try
            {
                var lines = File.ReadAllLines(path).Select(Parse).ToList();
                if (lines.Count > 0 && lines[^1].GetProperty("k").GetString() == "end") return lines;
            }
            catch (IOException) { }
            Thread.Sleep(100);
        }
        throw new Exception("tick log never ended: " + path);
    }
}
