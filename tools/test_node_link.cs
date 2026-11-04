using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using Zamboni3;

// Blaze's side of the node link (NodeLinkAuth, NodeLink) and the void rule (ServerFailures,
// plan 7.6 rule 1), with fake nodes on loopback. Arg: the link_v1.txt golden vectors.
internal static class NodeLinkTests
{
    private static readonly byte[] Key = Enumerable.Repeat((byte)0x5a, 32).ToArray();
    private static int checks;

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception("FAIL: " + message);
        checks++;
        Console.WriteLine("ok   " + message);
    }

    private static byte[] Body(byte[] frame) => frame[..^1];

    private sealed class FakeNode : IDisposable
    {
        private readonly TcpClient _client = new();
        private Stream _s = null!;
        private LinkChannel _tx = null!, _rx = null!;
        private readonly System.Threading.SemaphoreSlim _writing = new(1, 1);
        public JsonElement? Welcome;
        // Stops the heartbeats a live node sends every second (a hung node).
        public volatile bool Silent;

        public static async Task<FakeNode> Connect(int port, string id, byte[] key, IEnumerable<Guid>? instances = null)
        {
            var n = new FakeNode();
            await n._client.ConnectAsync(IPAddress.Loopback, port);
            n._s = n._client.GetStream();
            var challenge = JsonDocument.Parse(await n.Line() ?? throw new Exception("no challenge")).RootElement;
            var nonce = RandomNumberGenerator.GetBytes(16);
            var session = LinkChannel.SessionKey(key, Convert.FromHexString(challenge.GetProperty("nonce").GetString()!), nonce);
            n._tx = new LinkChannel(session, LinkChannel.FromNode);
            n._rx = new LinkChannel(session, LinkChannel.FromBlaze);
            await n.Send(new { t = "hello", node = id, site = "eu", nonce = Convert.ToHexString(nonce), build = "test", ports_total = 10,
                               instances = (instances ?? []).ToArray() });
            var line = await n.Line();
            n.Welcome = line == null ? null : n._rx.Open(line);
            if (n.Welcome != null)
                _ = Task.Run(async () =>
                {
                    while (!n.Silent && n._client.Connected)
                    {
                        try { await n.Send(new { t = "heartbeat", in_use = 0, total = 10, draining = false, instances = Array.Empty<Guid>() }); }
                        catch (Exception) { return; }
                        await Task.Delay(1000);
                    }
                });
            return n;
        }

        public async Task Send(object frame)
        {
            await _writing.WaitAsync();
            try { await _s.WriteAsync(_tx.Seal(JsonSerializer.Serialize(frame))); }
            finally { _writing.Release(); }
        }

        public async Task<byte[]?> Line()
        {
            var line = new MemoryStream();
            var one = new byte[1];
            while (await _s.ReadAsync(one) == 1)
            {
                if (one[0] == '\n') return line.ToArray();
                line.WriteByte(one[0]);
            }
            return null;
        }

        // The next frame of type t; heartbeats and others are skipped.
        public async Task<JsonElement> Recv(string t)
        {
            while (await Line() is { } line)
            {
                var v = _rx.Open(line) ?? throw new Exception("frame from Blaze failed its MAC");
                if (v.GetProperty("t").GetString() == t) return v;
            }
            throw new Exception($"link closed before {t}");
        }

        // Answers Blaze's next command of type t with status (and the instance address for a reserve).
        public async Task Answer(string t, string status = "ok", int port = 47801)
        {
            var cmd = await Recv(t);
            await Send(new { t = "result", id = cmd.GetProperty("id").GetInt64(), status, host = "127.0.0.1", port });
        }

        public void Dispose() => _client.Dispose();
    }

    private static async Task<bool> Eventually(Func<bool> condition, int ms)
    {
        var clock = Stopwatch.StartNew();
        while (clock.ElapsedMilliseconds < ms)
        {
            if (condition()) return true;
            await Task.Delay(20);
        }
        return condition();
    }

    public static async Task<int> Main(string[] args)
    {
        try
        {
            Auth(File.ReadAllLines(args[0]));
            Keys();
            await VoidRule();
            await Link();
            Console.WriteLine($"Node link tests: {checks} checks passed");
            return 0;
        }
        catch (Exception e)
        {
            Console.WriteLine(e);
            return 1;
        }
    }

    private static void Auth(string[] golden)
    {
        var k = LinkChannel.SessionKey(Enumerable.Repeat((byte)0x11, 32).ToArray(), Enumerable.Repeat((byte)0x22, 16).ToArray(),
                                       Enumerable.Repeat((byte)0x33, 16).ToArray());
        Check(Convert.ToHexString(k).ToLowerInvariant() == golden[0], "session key matches the golden vector (and rinkside-node)");
        var hello = new LinkChannel(k, LinkChannel.FromNode).Seal("{\"t\":\"hello\"}");
        Check(Encoding.UTF8.GetString(Body(hello)) == golden[1], "first node frame matches the golden vector");

        var tx = new LinkChannel(k, LinkChannel.FromNode);
        var rx = new LinkChannel(k, LinkChannel.FromNode);
        var (a, b) = (tx.Seal("{\"n\":1}"), tx.Seal("{\"n\":2}"));
        Check(rx.Open(Body(b)) == null, "a frame out of order is rejected");
        Check(rx.Open(Body(a))?.GetProperty("n").GetInt32() == 1, "frames open in order");
        Check(rx.Open(Body(a)) == null, "a replayed frame is rejected");
        Check(rx.Open(Body(b)) != null, "the next frame still opens");
        var wrong = new LinkChannel(LinkChannel.SessionKey(new byte[32], new byte[16], new byte[16]), LinkChannel.FromNode);
        Check(wrong.Open(Body(new LinkChannel(k, LinkChannel.FromNode).Seal("{}"))) == null, "a frame under another key is rejected");
        var reflected = new LinkChannel(k, LinkChannel.FromBlaze);
        Check(reflected.Open(Body(new LinkChannel(k, LinkChannel.FromNode).Seal("{}"))) == null, "a frame reflected to its sender is rejected");
        var tampered = new LinkChannel(k, LinkChannel.FromNode).Seal("{\"status\":\"ok\"}");
        tampered[^4] = (byte)'x';
        Check(new LinkChannel(k, LinkChannel.FromNode).Open(Body(tampered)) == null, "a tampered frame is rejected");
        Check(new LinkChannel(k, LinkChannel.FromNode).Open("short {}"u8.ToArray()) == null, "a malformed frame is rejected");
    }

    private static void Keys()
    {
        var hex = Convert.ToHexString(Key);
        var keys = NodeLinkServer.ParseKeys(new[] { "# nodes", "", $"eu-1 {hex}", $"  us-1\t{hex.ToLowerInvariant()}  " });
        Check(keys.Count == 2 && keys["eu-1"].SequenceEqual(Key) && keys["us-1"].SequenceEqual(Key), "keys file parses");
        foreach (var bad in new[] { "eu-1", $"eu-1 {hex[..62]}", $"eu-1 {hex[..62]}zz", $"eu-1 {hex} extra" })
        {
            try
            {
                NodeLinkServer.ParseKeys(new[] { bad });
                Check(false, $"bad keys line refused: {bad}");
            }
            catch (FormatException e)
            {
                Check(!e.Message.Contains(hex[..16], StringComparison.OrdinalIgnoreCase), "a bad keys line is refused without echoing it");
            }
        }
    }

    private static async Task VoidRule()
    {
        var failures = new ServerFailures();
        var (a, b, c) = (Guid.NewGuid(), Guid.NewGuid(), Guid.NewGuid());

        var clock = Stopwatch.StartNew();
        Check(await failures.ForfeitStands(a.ToString(), TimeSpan.FromMilliseconds(200)) && clock.ElapsedMilliseconds >= 190,
              "a forfeit stands after its wait when the server did not fail");

        clock.Restart();
        var waiting = failures.ForfeitStands(b.ToString(), TimeSpan.FromSeconds(30));
        await Task.Delay(100);
        Check(!waiting.IsCompleted, "the forfeit is still waiting");
        Check(failures.Fail(b), "server failure recorded");
        Check(!await waiting && clock.ElapsedMilliseconds < 5000, "a server failure during the wait cancels the forfeit at once");
        Check(!failures.Fail(b), "a second failure of the same match is not new");

        Check(failures.Fail(c) && failures.Failed(c) && failures.Failed(c.ToString().ToUpperInvariant()), "failed matches are known by UUID in any case");
        clock.Restart();
        Check(!await failures.ForfeitStands(c.ToString(), TimeSpan.FromSeconds(30)) && clock.ElapsedMilliseconds < 1000,
              "a forfeit for an already failed match is refused without waiting");
        Check(!failures.Failed(a) && !failures.Failed("not a uuid"), "other matches are untouched");

        // The two decisions ResultForwarder routes through: Complete() and DecideForfeit().
        var (d, e) = (Guid.NewGuid(), Guid.NewGuid());
        bool sent = false;
        Check(!failures.VoidResult(d.ToString(), ref sent) && !sent, "a result for a healthy match is posted");
        failures.Fail(d);
        Check(failures.VoidResult(d.ToString(), ref sent) && sent, "a result for a failed match is dropped and marked sent");
        bool lateSent = false;
        Check(failures.VoidResult(d.ToString(), ref lateSent) && lateSent, "a late report after the failure posts nothing");
        bool marked = false;
        var cancelled = failures.CancelForfeit(e.ToString(), TimeSpan.FromSeconds(30), () => marked = true);
        await Task.Delay(100);
        failures.Fail(e);
        Check(await cancelled && marked, "a waiting forfeit is cancelled and its game marked sent");
        bool markedStands = false;
        Check(!await failures.CancelForfeit(Guid.NewGuid().ToString(), TimeSpan.FromMilliseconds(50), () => markedStands = true) && !markedStands,
              "a forfeit that stands leaves its game alone");
    }

    private static async Task Link()
    {
        var hex = Convert.ToHexString(Key);
        var server = new NodeLinkServer(NodeLinkServer.ParseKeys(new[] { $"eu-1 {hex}", $"us-1 {hex}" }));
        var failed = new ConcurrentDictionary<Guid, string>();
        var started = new ConcurrentBag<Guid>();
        var left = new ConcurrentBag<(Guid, byte)>();
        server.ServerFailure = (g, why) => failed[g] = why;
        server.PlayStarted = g => started.Add(g);
        server.PlayerLeaving = (g, s) => left.Add((g, s));
        server.Log = m => Console.WriteLine("  blaze> " + m);
        var port = server.Start(IPAddress.Loopback, 0);
        try
        {
            using (var intruder = await FakeNode.Connect(port, "eu-1", new byte[32]))
                Check(intruder.Welcome == null && !server.Connected("eu-1"), "a node with the wrong key is refused");
            using (var stranger = await FakeNode.Connect(port, "xx-9", Key))
                Check(stranger.Welcome == null, "an unknown node id is refused");

            var eu = await FakeNode.Connect(port, "eu-1", Key);
            Check(eu.Welcome?.GetProperty("t").GetString() == "welcome" && server.Connected("eu-1"), "node eu-1 is welcomed");
            Check(eu.Welcome!.Value.GetProperty("keep").GetArrayLength() == 0, "welcome keeps nothing Blaze did not place");
            Check((await eu.Recv("heartbeat")).ValueKind == JsonValueKind.Object, "Blaze sends heartbeats");

            // Placement and commands.
            var (g1, g2, g3) = (Guid.NewGuid(), Guid.NewGuid(), Guid.NewGuid());
            var reserving = server.Reserve("eu", 7, g1, "dedicated", "NHL16_1.00", 12);
            await eu.Answer("reserve");
            Check(await reserving == ("ok", "127.0.0.1", 47801), "reserve goes to the node and returns its address");
            var joining = server.Join(g1, 2, "192.0.2.10");
            await eu.Answer("join");
            Check(await joining == "ok", "join is answered by the node");
            reserving = server.Reserve("eu", 8, g2, "dedicated", "NHL16_1.00", 12);
            await eu.Answer("reserve");
            await reserving;
            reserving = server.Reserve("eu", 9, g3, "dedicated", "NHL16_1.00", 12);
            await eu.Answer("reserve", "no_capacity");
            Check((await reserving).Status == "no_capacity" && server.Games("eu-1").Count == 2, "a refused reserve is not placed");

            await eu.Send(new { t = "play_started", uuid = g1 });
            await eu.Send(new { t = "player_leaving", uuid = g1, slot = 2 });
            Check(await Eventually(() => started.Contains(g1) && left.Contains((g1, (byte)2)), 2000), "PlayStarted and PlayerLeaving reach Blaze");

            // A node may only speak for its own games.
            var us = await FakeNode.Connect(port, "us-1", Key);
            await us.Send(new { t = "instance_ended", uuid = g2, abnormal = true, code = 7 });
            await us.Send(new { t = "play_started", uuid = g2 });
            await Task.Delay(300);
            Check(!failed.ContainsKey(g2) && !started.Contains(g2), "another node cannot end or start eu-1's game");

            // Void rule: an abnormal end fails that game only; a normal end fails nothing.
            await eu.Send(new { t = "instance_ended", uuid = g2, abnormal = false, code = 0 });
            await eu.Send(new { t = "instance_ended", uuid = g1, abnormal = true, code = 7 });
            Check(await Eventually(() => failed.ContainsKey(g1), 2000) && !failed.ContainsKey(g2), "a relay crash is a server failure for its game alone");
            var destroying = server.Destroy(g1);
            await eu.Answer("destroy");
            Check(await destroying == "ok", "the crashed game is still destroyed on its node, which frees its port");

            // A short drop: the node reconnects within 5 s and keeps its games.
            eu.Dispose();
            await Task.Delay(500);
            eu = await FakeNode.Connect(port, "eu-1", Key, new[] { g2 });
            Check(eu.Welcome!.Value.GetProperty("keep").EnumerateArray().Select(k => Guid.Parse(k.GetString()!)).SequenceEqual(new[] { g2 }),
                  "a node back within 5 s keeps its games");
            await Task.Delay(5500);
            Check(!failed.ContainsKey(g2), "and none of them failed");

            // Killed: the connection closes and no node comes back.
            var clock = Stopwatch.StartNew();
            eu.Dispose();
            Check(await Eventually(() => failed.ContainsKey(g2), 8000), $"a node gone for 5 s fails its games ({failed.GetValueOrDefault(g2)})");
            Check(clock.ElapsedMilliseconds is > 4000 and < 7000, $"declared lost after {clock.ElapsedMilliseconds} ms");
            Check(!server.Connected("eu-1") && server.Games("eu-1").Count == 0, "the lost node and its games are forgotten");

            // Hung: connected but silent (no heartbeats) is lost the same way.
            var g4 = Guid.NewGuid();
            reserving = server.Reserve("us", 10, g4, "dedicated", "NHL16_1.00", 12);
            await us.Answer("reserve");
            await reserving;
            us.Silent = true;
            await us.Send(new { t = "heartbeat", in_use = 1, total = 10, draining = false, instances = new[] { g4 } });
            clock.Restart();
            Check(await Eventually(() => failed.ContainsKey(g4), 8000), "a silent node fails its games");
            Check(clock.ElapsedMilliseconds is > 4000 and < 7000, $"declared lost after {clock.ElapsedMilliseconds} ms of silence");
            us.Dispose();

            // Back after it was declared lost: its games are gone, so welcome keeps none.
            var back = await FakeNode.Connect(port, "us-1", Key, new[] { g4 });
            Check(back.Welcome!.Value.GetProperty("keep").GetArrayLength() == 0, "a node back after being lost keeps nothing");
            back.Dispose();
            Check(failed.Count == 3, "exactly three games failed");
        }
        finally
        {
            server.Stop();
        }
    }
}
