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

// Relay telemetry and the tick log: the sink, tick log retention and the uploader, then a relay
// on loopback driven by two fake games, checked for no address in its telemetry.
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
        SinkBatchesAndDrops();
        TickLogRetention();
        UploaderHttp().GetAwaiter().GetResult();
        RelayEndToEnd();
        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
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
        var tick = log.Rent(1, false, 2);
        tick.Add(new TickLog.Entry(0, 2, 1, new byte[] { 1, 2 }));
        log.Tick(tick);
        log.Close();
        var lines = WaitForEnd(log.Path);
        Check(!File.Exists(old) && File.Exists(other), "logs past retention are deleted, nothing else");
        Check(lines.Count == 3 && lines[1].GetProperty("e")[0].GetProperty("p").GetString() == "AQI=", "setup, tick (payload base64), end");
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
        Check(!lines.Any(l => l.Contains("127.0.0")), "no address in telemetry");
        TelemetrySink.Enabled = false;
        a.Close(); b.Close(); stray.Close();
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
