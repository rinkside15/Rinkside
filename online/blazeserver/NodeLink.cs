#nullable enable
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Zamboni3;

// Blaze's end of the node link (documentation/servers/orchestrator-design.md section 10, contract C): game
// hosts running rinkside-node dial in, prove their per-node key and take reserve, join,
// destroy and reset commands. They report heartbeats, PlayStarted, PlayerLeaving and
// instance ends. A node silent for LostAfter (killed, hung, or cut off) is lost, and every
// game on it is a server failure. No Blaze types here, so the tests compile it alone.
public sealed class NodeLinkServer
{
    public const int HeartbeatMs = 1000;
    public static readonly TimeSpan LostAfter = TimeSpan.FromSeconds(5);
    // A reserve waits for the relay to start (the node gives it 5 s).
    public static readonly TimeSpan ReplyTimeout = TimeSpan.FromSeconds(10);
    private const int MaxLine = 64 * 1024;

    public Action<Guid, byte>? PlayerLeaving;
    public Action<Guid>? PlayStarted;
    // An observer's relay hello (game, observer name, its address): Blaze takes that observer's
    // sign-in only from there. The node forwards the relay's observer_hello event.
    public Action<Guid, string, string>? ObserverHello;
    public Action<Guid, string>? ServerFailure;
    public Action<string> Log = _ => { };

    private readonly IReadOnlyDictionary<string, byte[]> _keys;
    private readonly ConcurrentDictionary<string, Node> _nodes = new();
    // Which node runs each game: events about a game are taken from that node only.
    private readonly ConcurrentDictionary<Guid, string> _games = new();
    // Games whose Reserve has not returned yet.
    private readonly ConcurrentDictionary<Guid, byte> _reserving = new();
    private TcpListener? _listener;

    public NodeLinkServer(IReadOnlyDictionary<string, byte[]> keys) => _keys = keys;

    // "<node id> <64 hex key>" per line; blank lines and '#' comments are skipped.
    public static Dictionary<string, byte[]> ParseKeys(IEnumerable<string> lines)
    {
        var keys = new Dictionary<string, byte[]>();
        var n = 0;
        foreach (var raw in lines)
        {
            n++;
            var line = raw.Trim();
            if (line.Length == 0 || line.StartsWith('#')) continue;
            var parts = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            byte[]? key = null;
            if (parts.Length == 2 && parts[1].Length == 64)
                try { key = Convert.FromHexString(parts[1]); } catch (FormatException) { }
            // The line itself is never echoed: it holds a key.
            keys[parts[0]] = key ?? throw new FormatException($"node keys line {n}: expected <node id> <64 hex characters>");
        }
        return keys;
    }

    public int Start(IPAddress ip, int port)
    {
        _listener = new TcpListener(ip, port);
        _listener.Start();
        _ = Task.Run(async () =>
        {
            while (true)
            {
                TcpClient client;
                try { client = await _listener.AcceptTcpClientAsync(); }
                catch (ObjectDisposedException) { return; }
                catch (SocketException) { continue; }
                _ = Task.Run(() => Serve(client));
            }
        });
        return ((IPEndPoint)_listener.LocalEndpoint).Port;
    }

    public void Stop() => _listener?.Stop();

    public bool Connected(string node) => _nodes.ContainsKey(node);

    public IReadOnlyCollection<Guid> Games(string node) => _games.Where(g => g.Value == node).Select(g => g.Key).ToList();

    private sealed class Node(string id, string site, Stream stream, LinkChannel tx)
    {
        public readonly string Id = id, Site = site;
        public readonly Stream Stream = stream;
        public readonly LinkChannel Tx = tx;
        public readonly SemaphoreSlim WriteLock = new(1, 1);
        public readonly ConcurrentDictionary<long, TaskCompletionSource<JsonElement?>> Pending = new();
        public readonly CancellationTokenSource Closed = new();
        public long NextId;
        public volatile int InUse, Total;
        public volatile bool Draining;
        public DateTime LastFrame = DateTime.UtcNow;
    }

    private async Task Serve(TcpClient client)
    {
        using var owned = client;
        // Not a BufferedStream: it serialises reads and writes, so a waiting read would hold up heartbeats.
        var stream = client.GetStream();
        var reader = new LineReader(stream);
        var peer = client.Client.RemoteEndPoint?.ToString() ?? "?";
        var nonce = RandomNumberGenerator.GetBytes(16);
        Node? node = null;
        try
        {
            await stream.WriteAsync(Encoding.ASCII.GetBytes($"{{\"t\":\"challenge\",\"v\":1,\"nonce\":\"{Convert.ToHexString(nonce).ToLowerInvariant()}\"}}\n"));
            var line = await reader.Read();
            if (line == null) return;
            // Read the node's name and nonce before the MAC is checked: the key depends on them.
            string? id = null, site = null;
            byte[]? nodeNonce = null;
            var listed = new HashSet<Guid>();
            int total = 0;
            try
            {
                using var doc = JsonDocument.Parse(line.AsMemory(Math.Min(65, line.Length)));
                var hello = doc.RootElement;
                if (hello.GetProperty("t").GetString() == "hello")
                {
                    id = hello.GetProperty("node").GetString();
                    site = hello.TryGetProperty("site", out var s) ? s.GetString() : "";
                    nodeNonce = Convert.FromHexString(hello.GetProperty("nonce").GetString() ?? "");
                    total = hello.GetProperty("ports_total").GetInt32();
                    foreach (var u in hello.GetProperty("instances").EnumerateArray())
                        if (Guid.TryParse(u.GetString(), out var g)) listed.Add(g);
                }
            }
            catch (Exception e) when (e is JsonException or FormatException or InvalidOperationException or KeyNotFoundException) { }
            if (id == null || nodeNonce is not { Length: 16 } || !_keys.TryGetValue(id, out var key))
            {
                Log($"node link: refused {peer}: no hello from a known node");
                return;
            }
            var session = LinkChannel.SessionKey(key, nonce, nodeNonce);
            var rx = new LinkChannel(session, LinkChannel.FromNode);
            if (rx.Open(line) == null)
            {
                Log($"node link: refused {peer}: node {id} failed authentication");
                return;
            }
            node = new Node(id, site ?? "", stream, new LinkChannel(session, LinkChannel.FromBlaze)) { InUse = listed.Count, Total = total };
            // Replaced before the old connection closes, so closing it is no loss.
            Node? old = null;
            var keep = new List<Guid>();
            // Under the lock Closed() takes, so a reconnect sees the games either before an old
            // connection's loss fails them or not at all.
            lock (_loss)
            {
                _nodes.AddOrUpdate(id, node, (_, prev) => { old = prev; return node; });
                // A game Blaze placed here that the node no longer runs ended while the link was down.
                foreach (var game in Games(id))
                {
                    if (listed.Contains(game)) keep.Add(game);
                    // A reserve still waiting on the old connection fails over by itself.
                    else if (!_reserving.ContainsKey(game)) Fail(game, $"node {id} reconnected without it");
                }
            }
            old?.Closed.Cancel();
            await Send(node, new { t = "welcome", heartbeat_ms = HeartbeatMs, keep });
            Log($"node link: node {id} (site '{node.Site}', {total} ports) connected from {peer}; kept {keep.Count} games");
            _ = Heartbeats(node);

            while (!node.Closed.IsCancellationRequested)
            {
                line = await reader.Read(node.Closed.Token);
                if (line == null) break;
                if (rx.Open(line) is not { } frame)
                {
                    Log($"node link: node {id}: bad MAC; closing");
                    break;
                }
                node.LastFrame = DateTime.UtcNow;
                Handle(node, frame);
            }
        }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException or OperationCanceledException)
        {
        }
        finally
        {
            if (node != null) await Closed(node);
        }
    }

    // The connection is gone. The node is lost unless it reconnects within LostAfter of its last frame.
    private readonly object _loss = new();

    private async Task Closed(Node node)
    {
        node.Closed.Cancel();
        foreach (var pending in node.Pending.Values) pending.TrySetResult(null);
        var left = node.LastFrame + LostAfter - DateTime.UtcNow;
        if (left > TimeSpan.Zero) await Task.Delay(left);
        lock (_loss)
        {
            if (!_nodes.TryRemove(new KeyValuePair<string, Node>(node.Id, node))) return;  // it reconnected
            Log($"node link: node {node.Id} lost: no frame for {LostAfter.TotalSeconds:0} s");
            foreach (var game in Games(node.Id)) Fail(game, $"node {node.Id} lost");
        }
    }

    // The node and its instance are gone, so Blaze forgets where the game ran.
    private void Fail(Guid game, string why)
    {
        if (_games.TryRemove(game, out _)) ServerFailure?.Invoke(game, why);
    }

    private bool Owns(Node node, JsonElement frame, out Guid game)
    {
        game = Guid.Empty;
        return frame.TryGetProperty("uuid", out var u) && Guid.TryParse(u.GetString(), out game) &&
               _games.TryGetValue(game, out var owner) && owner == node.Id;
    }

    private void Handle(Node node, JsonElement frame)
    {
        try
        {
            switch (frame.GetProperty("t").GetString())
            {
                case "result":
                    if (node.Pending.TryRemove(frame.GetProperty("id").GetInt64(), out var pending)) pending.TrySetResult(frame);
                    break;
                case "heartbeat":
                    node.InUse = frame.GetProperty("in_use").GetInt32();
                    node.Total = frame.GetProperty("total").GetInt32();
                    node.Draining = frame.TryGetProperty("draining", out var d) && d.ValueKind == JsonValueKind.True;
                    break;
                case "player_leaving":
                    if (Owns(node, frame, out var left)) PlayerLeaving?.Invoke(left, frame.GetProperty("slot").GetByte());
                    break;
                case "play_started":
                    if (Owns(node, frame, out var started)) PlayStarted?.Invoke(started);
                    break;
                case "observer_hello":
                    if (Owns(node, frame, out var watched))
                        ObserverHello?.Invoke(watched, frame.GetProperty("name").GetString()!, frame.GetProperty("ip").GetString()!);
                    break;
                case "instance_ended":
                    // Still mapped: the node holds the crashed instance's port until Blaze destroys it.
                    if (Owns(node, frame, out var ended) && frame.GetProperty("abnormal").GetBoolean())
                        ServerFailure?.Invoke(ended, $"its relay on node {node.Id} ended abnormally (code {frame.GetProperty("code")})");
                    break;
                case "alert":
                    Log($"node link: node {node.Id}: {frame}");
                    break;
                // Unknown types are ignored: that is how the protocol grows.
            }
        }
        catch (Exception e) when (e is KeyNotFoundException or InvalidOperationException or FormatException)
        {
            Log($"node link: node {node.Id}: malformed {frame}");
        }
    }

    private async Task Heartbeats(Node node)
    {
        try
        {
            while (!node.Closed.IsCancellationRequested)
            {
                await Task.Delay(HeartbeatMs, node.Closed.Token);
                await Send(node, new { t = "heartbeat" });
            }
        }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException or OperationCanceledException)
        {
            node.Closed.Cancel();
        }
    }

    private static async Task Send(Node node, object frame)
    {
        await node.WriteLock.WaitAsync();
        try
        {
            await node.Stream.WriteAsync(node.Tx.Seal(JsonSerializer.Serialize(frame)));
        }
        finally { node.WriteLock.Release(); }
    }

    // A command and its result frame; null when the node did not answer or the link dropped.
    private async Task<JsonElement?> Request(Node node, Dictionary<string, object> frame)
    {
        var id = Interlocked.Increment(ref node.NextId);
        var reply = new TaskCompletionSource<JsonElement?>(TaskCreationOptions.RunContinuationsAsynchronously);
        node.Pending[id] = reply;
        frame["id"] = id;
        try
        {
            await Send(node, frame);
            // A link that closes after Closed() failed the pending requests must not leave this one waiting.
            return await reply.Task.WaitAsync(ReplyTimeout, node.Closed.Token);
        }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException or TimeoutException or OperationCanceledException)
        {
            return null;
        }
        finally { node.Pending.TryRemove(id, out _); }
    }

    private static string Status(JsonElement? result) =>
        result is { } r && r.TryGetProperty("status", out var s) ? s.GetString() ?? "error" : "error";

    // Placement: a node on the creator's best ping site first, then the emptiest; full and
    // draining nodes are skipped. Returns "ok" with the instance's address, else "no_capacity" or "error".
    public async Task<(string Status, string Host, int Port)> Reserve(string? site, ulong gameId, Guid uuid, string topology, string protocol, int maxPlayers)
    {
        var candidates = _nodes.Values.Where(n => !n.Draining && n.InUse < n.Total)
            .OrderBy(n => n.Site == site ? 0 : 1).ThenBy(n => (double)n.InUse / n.Total).ToList();
        var status = "no_capacity";
        _reserving[uuid] = 0;
        try
        {
            foreach (var node in candidates)
            {
                // Mapped first: the node may report on the game as soon as it starts.
                _games[uuid] = node.Id;
                var result = await Request(node, new Dictionary<string, object>
                {
                    ["t"] = "reserve", ["game_id"] = gameId, ["uuid"] = uuid, ["topology"] = topology,
                    ["protocol"] = protocol, ["max_players"] = maxPlayers
                });
                status = Status(result);
                if (status == "ok" && result!.Value.TryGetProperty("host", out var host) && result.Value.TryGetProperty("port", out var port))
                    return ("ok", host.GetString() ?? "", port.GetInt32());
                _games.TryRemove(new KeyValuePair<Guid, string>(uuid, node.Id));
                // No answer: the node may still start the instance, and nothing else would release it.
                if (result == null && _nodes.TryGetValue(node.Id, out var current))
                    _ = Request(current, new Dictionary<string, object> { ["t"] = "destroy", ["uuid"] = uuid });
            }
            return (status == "ok" ? "error" : status, "", 0);
        }
        finally { _reserving.TryRemove(uuid, out _); }
    }

    public async Task<string> Join(Guid uuid, byte slot, string ip) =>
        _games.TryGetValue(uuid, out var id) && _nodes.TryGetValue(id, out var node)
            ? Status(await Request(node, new Dictionary<string, object> { ["t"] = "join", ["uuid"] = uuid, ["slot"] = slot, ["ip"] = ip }))
            : "error";

    public async Task<string> Destroy(Guid uuid)
    {
        if (!_games.TryRemove(uuid, out var id) || !_nodes.TryGetValue(id, out var node)) return "error";
        return Status(await Request(node, new Dictionary<string, object> { ["t"] = "destroy", ["uuid"] = uuid }));
    }

    // C11: the node's relay for this game closes that observer's stream. No id, no reply, as
    // the in-process ObserverStream.Revoke.
    public async Task Revoke(Guid uuid, string name)
    {
        if (!_games.TryGetValue(uuid, out var id) || !_nodes.TryGetValue(id, out var node)) return;
        try { await Send(node, new { t = "revoke", uuid, name }); }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException) { }
    }

    // Vote kick: the node's relay for this game drops the player in this slot. No reply.
    public async Task Kick(Guid uuid, byte slot)
    {
        if (!_games.TryGetValue(uuid, out var id) || !_nodes.TryGetValue(id, out var node)) return;
        try { await Send(node, new { t = "kick", uuid, slot }); }
        catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException) { }
    }

    public async Task Reset(string[] protocols)
    {
        foreach (var node in _nodes.Values)
            await Request(node, new Dictionary<string, object> { ["t"] = "reset", ["protocols"] = protocols });
    }

    private sealed class LineReader(Stream stream)
    {
        private readonly byte[] _buf = new byte[4096];
        private int _start, _end;

        // One frame without its LF: null on EOF or an over-long line. Throws
        // OperationCanceledException after LostAfter without a whole frame.
        public async Task<byte[]?> Read(CancellationToken closed = default)
        {
            var line = new MemoryStream();
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(closed);
            timeout.CancelAfter(LostAfter);
            while (line.Length <= MaxLine)
            {
                if (_start == _end)
                {
                    (_start, _end) = (0, await stream.ReadAsync(_buf, timeout.Token));
                    if (_end == 0) return null;
                }
                var lf = Array.IndexOf(_buf, (byte)'\n', _start, _end - _start);
                var stop = lf < 0 ? _end : lf;
                line.Write(_buf, _start, stop - _start);
                _start = lf < 0 ? _end : lf + 1;
                if (lf >= 0) return line.ToArray();
            }
            return null;
        }
    }
}
