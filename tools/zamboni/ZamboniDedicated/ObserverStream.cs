using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
using Microsoft.Win32.SafeHandles;
using NLog;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets.SubPackets;
using ZamboniDedicated.Telemetry;

namespace ZamboniDedicated;

// A hidden copy that plays the match from the relay's confirmed inputs and sends nothing
// (docs/netcode-research/observer-spec.md, section 5). It is never one of the relay's players.
public sealed class Observer
{
    public IPAddress Address { get; }
    public string Name { get; }
    // Its game's DirtySDK connection (Dedicated): null until that connects from Address.
    public ReliableConnection? Connection { get; set; }
    public IPEndPoint? Endpoint { get; set; }
    public bool Ready { get; set; }
    public bool ReadySent { get; set; }
    // Lobby messages and inputs it sent, which nobody gets.
    public int Ignored { get; set; }
    // Packets from its game in the current second (Dedicated's flood rule).
    public long PacketSecond { get; set; } = -1;
    public int PacketsThisSecond { get; set; }

    internal readonly TcpClient Tcp;
    internal readonly long JoinedMs;
    internal readonly int DelayMs;
    // Frames written to it so far.
    internal int Sent;
    // Pre-match lobby messages its game's connection has had (writer thread only).
    internal int LobbySent;
    // When the write in progress began (0: none): a write blocked past the limit drops it.
    internal long WriteSinceMs;
    // Set when a frame is appended, so its writer sends it at once.
    internal readonly SemaphoreSlim Wake = new(0, 1);
    internal volatile string? GoneWhy;

    internal Observer(IPAddress address, string name, TcpClient tcp, long joinedMs, int delayMs)
    {
        Address = address;
        Name = name;
        Tcp = tcp;
        JoinedMs = joinedMs;
        DelayMs = delayMs;
    }

    public override string ToString() => $"[{Name}][{Endpoint?.ToString() ?? Address.ToString()}]";
}

// The observers' input stream: TCP on the relay's UDP port number. The observer opens with
// "RSOBS 1 <token>\n" and gets "OK\n" (or "NO <why>\n" and a close), then every TICK frame of
// the match from its first round, as soon as it is built (the delay is 0: the user wants
// spectating as close to live as possible), and once a second a LIVE frame. Frames: u32 length (of what follows), u8 type, body; little-endian.
//   TICK (1): u32 relay tick, u8 flags (bit 0: catch-up), u8 roster version, u8 count, then per
//             connected player in slot order u8 slot, u8 input kind, u16 length, the input.
//   LIVE (2): u32 the newest relay tick the stream may send now.
//   LOBBY (3): u32 relay tick when forwarded, u8 sender slot, u16 length, the lobby message as
//             the players got it. Only messages forwarded once the match's TICK rounds began;
//             earlier ones reach the observer's game over its DirtySDK connection (C3b).
public sealed class ObserverStream
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    private const int HelloLimit = 512;
    private const int HelloTimeoutMs = 5000;
    private const int QueueLimitMs = 30000;
    // A joiner's catch-up (the match so far) must be sent within this, then the 30 s rule holds.
    private const int BacklogMs = 300000;
    // Hellos per address per minute (security fix 11: rate-limited).
    private const int HellosPerMinute = 20;
    private const int ChunkBytes = 64 * 1024;
    public const byte TickType = 1;
    public const byte LiveType = 2;
    public const byte LobbyType = 3;
    // A good hello (relay game id, observer name, its address). Blaze takes an '@' sign-in only
    // from an address that said one for that name (the pending-name gap).
    public static event Action<ulong, string, IPAddress>? Hello;

    // The streams of this process's relays by game id, for Revoke.
    private static readonly ConcurrentDictionary<ulong, ObserverStream> Streams = new();

    // Blaze took this observer out of the game (C8, C11): its stream ends and its token opens no
    // other on this relay. By game id for relays in Blaze's process; a managed relay gets the
    // node's stdin command (Dedicated.RevokeObserver).
    public static void Revoke(ulong gameId, string name)
    {
        if (Streams.TryGetValue(gameId, out var stream)) stream.Revoke(name);
    }

    public void Revoke(string name)
    {
        lock (_lock) _revoked.Add(name);
        foreach (var o in Live().Where(o => o.Name == name)) Drop(o, "Blaze took it out of the game");
    }

    private readonly string _key;
    private readonly ulong _gameId;
    private readonly int _maxObservers;
    private readonly int _delayMs;
    private readonly TcpListener _listener;
    private readonly Stopwatch _clock;
    private readonly TickLog? _tickLog;
    private readonly string _logScope;
    private readonly object _lock = new();
    // Every frame of the match, appended to a file that goes when the stream closes, so a late
    // joiner can fast-forward from the first round however long the match runs; only the index
    // (24 bytes a frame) stays in memory.
    private readonly SafeFileHandle _log;
    private long _logLength;
    private readonly List<(long Offset, int Length, long Ms, uint N)> _index = new();
    private readonly List<Observer> _observers = new();
    private readonly Dictionary<IPAddress, (long WindowMs, int Count)> _hellos = new();
    private readonly HashSet<string> _revoked = new();
    // Lobby messages forwarded before the match's first round (C3b): each observer's writer sends
    // them over its game's DirtySDK connection, from the first, once that connects.
    private readonly List<LobbyMessageSubPacket> _preMatchLobby = new();
    private volatile bool _closed, _closing;

    // null unless NHL_DEDICATED_OBSERVER_KEY is set: then the relay takes observers, at most
    // NHL_DEDICATED_OBSERVER_MAX at once (default 64: Blaze holds each game to its own cap).
    // delaySeconds: how far frames are held back; 0 in play (tests use more).
    public static ObserverStream? Open(IPAddress bind, int port, ulong gameId, Stopwatch clock, TickLog? tickLog, string logScope,
                                       int delaySeconds = 0)
    {
        var key = Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY");
        if (string.IsNullOrEmpty(key)) return null;
        int max = int.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_MAX"), out var m) && m > 0 ? m : 64;
        // A taken TCP port or no room for the log costs the observers, never the match.
        try { return new ObserverStream(key, bind, port, gameId, max, delaySeconds, clock, tickLog, logScope); }
        catch (Exception e) when (e is SocketException or IOException or UnauthorizedAccessException)
        {
            Logger.Warn($"{logScope}Observers off: {e.Message}");
            return null;
        }
    }

    private ObserverStream(string key, IPAddress bind, int port, ulong gameId, int maxObservers, int delaySeconds, Stopwatch clock,
                           TickLog? tickLog, string logScope)
    {
        _key = key;
        _gameId = gameId;
        _maxObservers = maxObservers;
        _delayMs = delaySeconds * 1000;
        _clock = clock;
        _tickLog = tickLog;
        _logScope = logScope;
        _log = File.OpenHandle(Path.Combine(Path.GetTempPath(), $"rinkside-observers-{gameId}-{port}-{Guid.NewGuid():N}.bin"),
            FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None, FileOptions.DeleteOnClose);
        _listener = new TcpListener(bind, port);
        try { _listener.Start(); }
        catch (SocketException)
        {
            _log.Dispose();
            throw;
        }
        if (gameId != 0) Streams[gameId] = this;
    }

    public void Start() => new Thread(AcceptLoop) { IsBackground = true, Name = "ObserverAccept" }.Start();

    // The observers that said a good hello and are still here.
    public List<Observer> Live()
    {
        lock (_lock) return _observers.Where(o => o.GoneWhy is null).ToList();
    }

    // Takes out the observers dropped since the last call (by Drop, a write error or the
    // observer's own close) for the relay to forget their connections.
    public List<Observer> Reap()
    {
        lock (_lock)
        {
            var gone = _observers.Where(o => o.GoneWhy is not null).ToList();
            _observers.RemoveAll(gone.Contains);
            return gone;
        }
    }

    public void Drop(Observer observer, string why)
    {
        lock (_lock)
        {
            if (observer.GoneWhy is not null) return;
            observer.GoneWhy = why;
        }
        Logger.Info($"Observer {observer} left: {why} (it sent {observer.Ignored} messages, dropped)");
        _tickLog?.Write(new { k = "observer", ev = "leave", name = observer.Name, why });
        try { observer.Tcp.Close(); } catch (Exception) { }
    }

    // One input round, as built for the players' CombinedInputs (tick thread: one positional
    // file write, then the writers pick it up).
    public void Tick(uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries) =>
        Append(TickFrame(n, catchUp, rosterVersion, entries), n);

    // A lobby message forwarded during the match (tick thread), in order with the TICK frames.
    public void Lobby(uint n, byte sender, byte[] payload) => Append(LobbyFrame(n, sender, payload), n);

    // A lobby message forwarded before the match (tick thread: only appends).
    public void PreMatchLobby(LobbyMessageSubPacket fragment)
    {
        lock (_lock)
        {
            _preMatchLobby.Add(fragment);
            WakeAll();
        }
    }

    // Under _lock.
    private void WakeAll()
    {
        foreach (var o in _observers)
            if (o.Wake.CurrentCount == 0)
                try { o.Wake.Release(); } catch (SemaphoreFullException) { }
    }

    // True once the match's first TICK round is in the log.
    public bool Ticking
    {
        get { lock (_lock) return _index.Count > 0; }
    }

    private void Append(byte[] frame, uint n)
    {
        long now = _clock.ElapsedMilliseconds;
        List<Observer> stuck;
        lock (_lock)
        {
            if (_closed) return;
            try { RandomAccess.Write(_log, frame, _logLength); }
            catch (Exception e) when (e is IOException or ObjectDisposedException)
            {
                // The match goes on without its log; every observer goes (they would miss rounds).
                Logger.Warn($"Observers off: the frame log failed ({e.Message})");
                _closed = true;
                foreach (var o in _observers.ToList()) _ = Task.Run(() => Drop(o, "the relay's frame log failed"));
                return;
            }
            _index.Add((_logLength, frame.Length, now, n));
            _logLength += frame.Length;
            WakeAll();
            stuck = _observers.Where(o => o.GoneWhy is null && Interlocked.Read(ref o.WriteSinceMs) is var since && since > 0 &&
                                          now - since > QueueLimitMs).ToList();
        }
        foreach (var o in stuck) Drop(o, $"a write to it blocked for {QueueLimitMs / 1000} s");
    }

    public static byte[] TickFrame(uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        var frame = new byte[4 + 1 + 4 + 3 + entries.Sum(e => 4 + e.Input.Payload.Length)];
        var span = frame.AsSpan();
        BinaryPrimitives.WriteUInt32LittleEndian(span, (uint)(frame.Length - 4));
        span[4] = TickType;
        BinaryPrimitives.WriteUInt32LittleEndian(span[5..], n);
        span[9] = (byte)(catchUp ? 1 : 0);
        span[10] = rosterVersion;
        span[11] = (byte)entries.Count;
        int at = 12;
        foreach (var (slot, input) in entries)
        {
            span[at] = slot;
            span[at + 1] = (byte)input.InputKind;
            BinaryPrimitives.WriteUInt16LittleEndian(span[(at + 2)..], (ushort)input.Payload.Length);
            input.Payload.CopyTo(span[(at + 4)..]);
            at += 4 + input.Payload.Length;
        }
        return frame;
    }

    public static byte[] LobbyFrame(uint n, byte sender, byte[] payload)
    {
        var frame = new byte[4 + 1 + 4 + 1 + 2 + payload.Length];
        BinaryPrimitives.WriteUInt32LittleEndian(frame, (uint)(frame.Length - 4));
        frame[4] = LobbyType;
        BinaryPrimitives.WriteUInt32LittleEndian(frame.AsSpan(5), n);
        frame[9] = sender;
        BinaryPrimitives.WriteUInt16LittleEndian(frame.AsSpan(10), (ushort)payload.Length);
        payload.CopyTo(frame, 12);
        return frame;
    }

    public static byte[] LiveFrame(uint n)
    {
        var frame = new byte[9];
        BinaryPrimitives.WriteUInt32LittleEndian(frame, 5);
        frame[4] = LiveType;
        BinaryPrimitives.WriteUInt32LittleEndian(frame.AsSpan(5), n);
        return frame;
    }

    // At the relay's end the match is over, so the delay no longer protects anything: what is
    // left goes out at once (up to 2 s), then every stream closes.
    public void Close()
    {
        _closing = true;
        _listener.Stop();
        Streams.TryRemove(new KeyValuePair<ulong, ObserverStream>(_gameId, this));
        var deadline = _clock.ElapsedMilliseconds + 2000;
        foreach (var o in Live())
        {
            while (o.GoneWhy is null && Volatile.Read(ref o.Sent) < FrameCount() && _clock.ElapsedMilliseconds < deadline) Thread.Sleep(10);
            Drop(o, "the relay stopped");
        }
        lock (_lock)
        {
            _closed = true;
            _log.Dispose();
        }
    }

    private int FrameCount()
    {
        lock (_lock) return _index.Count;
    }

    private void AcceptLoop()
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        Logger.Info($"Observers: listening on TCP {_listener.LocalEndpoint}");
        while (!_closing)
        {
            TcpClient tcp;
            try { tcp = _listener.AcceptTcpClient(); }
            catch (Exception) { return; }
            _ = Task.Run(() => Serve(tcp));
        }
    }

    // False when the address said too many hellos this minute.
    private bool CountHello(IPAddress peer)
    {
        long now = _clock.ElapsedMilliseconds;
        lock (_lock)
        {
            if (_hellos.Count > 4096) _hellos.Clear();
            var (window, count) = _hellos.GetValueOrDefault(peer, (now, 0));
            if (now - window >= 60000) (window, count) = (now, 0);
            _hellos[peer] = (window, count + 1);
            return count < HellosPerMinute;
        }
    }

    private async Task Serve(TcpClient tcp)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        var peer = ((IPEndPoint)tcp.Client.RemoteEndPoint!).Address;
        if (peer.IsIPv4MappedToIPv6) peer = peer.MapToIPv4();
        if (!CountHello(peer))
        {
            Logger.Debug($"Observer stream from {peer}: over {HellosPerMinute} hellos a minute, closed");
            tcp.Close();
            return;
        }
        Observer? observer = null;
        try
        {
            tcp.NoDelay = true;
            var stream = tcp.GetStream();
            var buffer = new byte[HelloLimit];
            int length = 0, end;
            using (var timeout = new CancellationTokenSource(HelloTimeoutMs))
            {
                while ((end = Array.IndexOf(buffer, (byte)'\n', 0, length)) < 0)
                {
                    if (length == HelloLimit) { await Refuse(tcp, peer, "bad-token"); return; }
                    int read = await stream.ReadAsync(buffer.AsMemory(length), timeout.Token);
                    if (read == 0) { tcp.Close(); return; }
                    length += read;
                }
            }
            var hello = Encoding.ASCII.GetString(buffer, 0, end).TrimEnd('\r');
            string name = "";
            var why = !hello.StartsWith("RSOBS 1 ") ? "bad-token"
                : ObserverToken.Check(_key, hello["RSOBS 1 ".Length..], _gameId, DateTimeOffset.UtcNow.ToUnixTimeSeconds(), out name);
            int delayMs = _delayMs;
            lock (_lock)
            {
                if (why is null && _revoked.Contains(name)) why = "expired";
                if (why is null && _observers.Count(o => o.GoneWhy is null) >= _maxObservers) why = "full";
                if (why is null && !_closing)
                {
                    observer = new Observer(peer, name, tcp, _clock.ElapsedMilliseconds, delayMs);
                    _observers.Add(observer);
                }
            }
            if (observer is null) { await Refuse(tcp, peer, why ?? "full"); return; }
            // OK goes out before the writer starts, so it is the first thing on the stream.
            await stream.WriteAsync("OK\n"u8.ToArray());
            Logger.Info($"Observer {observer} joined ({FrameCount()} frames to catch up, {delayMs / 1000} s behind live)");
            _tickLog?.Write(new { k = "observer", ev = "join", name });
            try { Hello?.Invoke(_gameId, name, peer); }
            catch (Exception e) { Logger.Warn($"observer hello handler: {e.Message}"); }
            new Thread(() => WriteLoop(observer)) { IsBackground = true, Name = "ObserverWriter" }.Start();

            // It sends nothing after the hello: a byte or its close ends it.
            if (length > end + 1) { Drop(observer, "sent bytes after its hello"); return; }
            var one = new byte[1];
            int more = await stream.ReadAsync(one);
            Drop(observer, more == 0 ? "closed its stream" : "sent bytes after its hello");
        }
        catch (OperationCanceledException)
        {
            Logger.Debug($"Observer stream from {peer}: no hello in {HelloTimeoutMs} ms");
            tcp.Close();
        }
        catch (Exception e)
        {
            if (observer is not null) Drop(observer, "stream error: " + e.Message);
            else tcp.Close();
        }
    }

    private static async Task Refuse(TcpClient tcp, IPAddress peer, string why)
    {
        Logger.Info($"Observer stream from {peer} refused: {why}");
        try { await tcp.GetStream().WriteAsync(Encoding.ASCII.GetBytes($"NO {why}\n")); } catch (Exception) { }
        tcp.Close();
    }

    // One per observer: sends the frames its delay has released, from the first round of the
    // match on, in chunks read back from the log, and a LIVE frame each second.
    private void WriteLoop(Observer observer)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        var buffer = new byte[ChunkBytes];
        int sent = 0, released = 0;
        long liveAt = 0;
        try
        {
            var stream = observer.Tcp.GetStream();
            while (observer.GoneWhy is null)
            {
                // The lobby so far to its game, once that connected (never under _lock: the tick
                // thread holds lock (observer) and then takes _lock).
                List<LobbyMessageSubPacket>? lobby = null;
                lock (_lock)
                    if (observer.Connection is not null && observer.LobbySent < _preMatchLobby.Count)
                        lobby = _preMatchLobby.GetRange(observer.LobbySent, _preMatchLobby.Count - observer.LobbySent);
                foreach (var fragment in lobby ?? [])
                {
                    lock (observer) observer.Connection!.Send([fragment]);
                    observer.LobbySent++;
                }

                long now = _clock.ElapsedMilliseconds;
                int count = 0;
                long from = 0, to = 0, due = 0;
                uint newest = 0;
                lock (_lock)
                {
                    if (_closed) return;
                    long cutoff = _closing ? long.MaxValue : now - observer.DelayMs;
                    while (released < _index.Count && _index[released].Ms <= cutoff) released++;
                    if (released > 0) newest = _index[released - 1].N;
                    // The next chunk: whole frames from `sent`, up to ChunkBytes (at least one).
                    if (sent < released)
                    {
                        from = _index[sent].Offset;
                        to = from;
                        while (sent + count < released && (count == 0 || to + _index[sent + count].Length - from <= ChunkBytes))
                            to += _index[sent + count++].Length;
                        var release = _index[sent].Ms + observer.DelayMs;
                        due = release < observer.JoinedMs ? observer.JoinedMs + BacklogMs : release;
                    }
                }
                // Also during a joiner's catch-up: it tells the joiner how far it must fast-forward.
                if (released > 0 && now - liveAt >= 1000)
                {
                    liveAt = now;
                    stream.Write(LiveFrame(newest));
                }
                if (count > 0)
                {
                    if (!_closing && now - due > QueueLimitMs)
                    {
                        Drop(observer, $"its stream fell {QueueLimitMs / 1000} s behind");
                        return;
                    }
                    var chunk = to - from <= buffer.Length ? buffer.AsSpan(0, (int)(to - from)) : new byte[to - from];
                    RandomAccess.Read(_log, chunk, from);
                    Interlocked.Exchange(ref observer.WriteSinceMs, Math.Max(1, now));
                    stream.Write(chunk);
                    Interlocked.Exchange(ref observer.WriteSinceMs, 0);
                    sent += count;
                    Volatile.Write(ref observer.Sent, sent);
                    continue;
                }
                observer.Wake.Wait(20);
            }
        }
        catch (Exception e)
        {
            Drop(observer, "write failed: " + e.Message);
        }
    }
}

// C3b: what a LOBBY frame carries is the buffer the game's 'osdk' receive (sub_8320F290) takes:
// "gamedata", the router type, the body. The relay's LobbyMessage is a NetGameLink stream
// fragment with its own header in front. HYPOTHESIS (the fragment layout is unproven, D3): the
// header is everything before "gamedata" in a message's first fragment (12 bytes expected:
// stream ident 'osdk', kind, size), and each later fragment of that message starts with a header
// as long. A message ends with a fragment shorter than fullSize (NHL_DEDICATED_LOBBY_GROUP, as
// the grouper judges it); without fullSize every fragment is a whole message.
public sealed class LobbyAssembler(int fullSize)
{
    private static readonly byte[] Magic = "gamedata"u8.ToArray();
    private readonly Dictionary<byte, (int Header, List<byte> Body)> _open = new();

    // The whole messages this fragment completes (none while one is open); a fragment that
    // neither starts nor continues one goes out as it came.
    public List<byte[]> Add(byte sender, byte[] fragment)
    {
        int start = fragment.AsSpan().IndexOf(Magic);
        List<byte> body;
        if (start >= 0)
        {
            body = new List<byte>(fragment[start..]);
            _open[sender] = (start, body);
        }
        else if (_open.TryGetValue(sender, out var open))
        {
            body = open.Body;
            body.AddRange(fragment.Skip(Math.Min(open.Header, fragment.Length)));
        }
        else return [fragment];
        if (fullSize > 0 && fragment.Length >= fullSize) return [];
        _open.Remove(sender);
        return [body.ToArray()];
    }
}
