using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Win32.SafeHandles;
using NLog;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets.SubPackets;
using ZamboniDedicated.Telemetry;

namespace ZamboniDedicated;

// A hidden copy that plays the match from the relay's confirmed inputs and sends nothing
// (documentation/archive/netcode-research/observer-spec.md, section 5). It is never one of the relay's players.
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
    // Its game sent a lobby message, so its lobby streams are up: the pre-match lobby may go.
    public volatile bool LobbyReady;
    // Packets from its game in the current second (Dedicated's flood rule).
    public long PacketSecond { get; set; } = -1;
    public int PacketsThisSecond { get; set; }

    internal readonly Socket Socket;
    internal readonly long JoinedMs;
    internal volatile string? GoneWhy;
    // The fan-out thread's alone:
    internal long Cursor;                        // bytes of the log sent
    internal long ChunkEnd;                      // the frame boundary the send under way stops at
    internal long BehindSinceMs = -1;
    internal bool CaughtUp;
    internal readonly byte[] LiveBuffer = new byte[9];
    internal int LiveLeft;                       // bytes of LiveBuffer not sent yet
    internal long LiveAtMs = long.MinValue / 2;
    internal int LobbySent;                      // pre-match lobby messages its game has had

    internal Observer(IPAddress address, string name, Socket socket, long joinedMs)
    {
        Address = address;
        Name = name;
        Socket = socket;
        JoinedMs = joinedMs;
    }

    public override string ToString() => $"[{Name}][{Endpoint?.ToString() ?? Address.ToString()}]";
}

// The observers' input stream: TCP on the relay's UDP port number. The observer opens with
// "RSOBS 1 <token>\n" and gets "OK\n" (or "NO <why>\n" and a close), then every frame of the
// match from its first round, as soon as it is built (no delay: the user wants spectating as close
// to live as possible), and about once a second a LIVE frame. Frames: u32 length (of what follows),
// u8 type, body; little-endian.
//   TICK (1): u32 relay tick, u8 flags (bit 0: catch-up), u8 roster version, u8 count, then per
//             connected player in slot order u8 slot, u8 input kind, u16 length, the input.
//   LIVE (2): u32 the newest relay tick the stream may send now.
//   LOBBY (3): u32 relay tick when forwarded, u8 sender slot, u16 length, the lobby message as
//             the players got it. Only messages forwarded once the match's TICK rounds began;
//             earlier ones reach the observer's game over its DirtySDK connection (C3b).
//   SNAP (4): a faceoff checkpoint ("RSC1", online/client/diagnostics/c1.h), as a player's game sent it
//             (documentation/online/spectating-live-join.md section 4): "RSC1 1\n", u32 length, the checkpoint,
//             on this port, from a player's address. Each faceoff's goes in once the agreement
//             decided it (TakeSnap, Decide); a joiner gets the newest one before anything else,
//             then the log.
//
// Cost (the host has 2 cores): the tick thread writes each frame once into a shared log of
// pooled 64 KB blocks, with no allocation or lock, and wakes one fan-out thread at most once a
// tick (Kick). That thread sends each observer everything new in one non-blocking gather send
// straight from the blocks; a socket that is full just waits for the next wake, and an observer
// that stays behind is dropped, so nothing blocks and no observer has a queue of its own.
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
    private const int BlockShift = 16;
    private const int BlockSize = 1 << BlockShift;
    // Kept in memory; older blocks go to a file a late joiner's catch-up reads back.
    private const int MemoryBlocks = (32 << 20) / BlockSize;
    // At most this much of one observer's log per send, so one joiner's catch-up cannot hold the others.
    private const int SendChunk = 256 * 1024;
    private const int SocketBuffer = 256 * 1024;
    public const byte TickType = 1;
    public const byte LiveType = 2;
    public const byte LobbyType = 3;
    public const byte SnapType = 4;
    private const int SnapLimit = 64 * 1024;
    // Is this the address of one of the match's players (Dedicated)? Checkpoints come only from them.
    public Func<IPAddress, bool>? IsPlayer { get; set; }
    // For CheckpointCompare: the players at an address ("[id][ip][slot n]"), and how many play.
    public Func<IPAddress, string>? PlayersAt { get; set; }
    public Func<int>? PlayerCount { get; set; }
    // How many players play from an address: its copies' votes on a faceoff's checkpoint (1 when unset).
    public Func<IPAddress, int>? SlotsAt { get; set; }
    private readonly CheckpointCompare _compare = new();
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
        foreach (var o in _live)
            if (o.Name == name) Drop(o, "Blaze took it out of the game");
    }

    private readonly string _key;
    private readonly ulong _gameId;
    private readonly int _maxObservers;
    private readonly TcpListener _listener;
    private readonly Stopwatch _clock;
    private readonly TickLog? _tickLog;
    private readonly string _logScope;
    private readonly string _spillPath;
    private readonly object _lock = new();

    // The log: every frame of the match, back to back, in 64 KB blocks (a null block is in the
    // spill file at the same offset). The tick thread alone writes it; _published is how much the
    // fan-out may read, always a frame boundary. _boundary[b] is the end of the last frame that
    // ends in block b, so sends can stop on a boundary, where a LIVE frame may go.
    private volatile byte[]?[] _blocks = new byte[]?[64];
    private volatile long[] _boundary = new long[64];
    private readonly object _blockLock = new();
    private readonly ConcurrentQueue<byte[]> _pool = new();
    private long _length;
    private long _published;
    private uint _lastTick;
    private int _dirty;
    private byte[] _scratch = new byte[2048];      // tick thread: the frame being built

    // The fan-out thread's alone.
    private SafeFileHandle? _spill;
    private bool _spillFailed;
    private int _firstInMemory;
    private readonly byte[] _fileChunk = new byte[BlockSize];
    private readonly List<ArraySegment<byte>> _segments = new(8);
    private readonly List<LobbyMessageSubPacket> _lobbyCopy = new();

    private readonly List<Observer> _observers = new();              // under _lock
    private volatile Observer[] _live = [];                          // rebuilt when _observers changes
    private readonly ConcurrentQueue<Observer> _gone = new();
    private readonly Dictionary<IPAddress, (long WindowMs, int Count)> _hellos = new();
    private readonly HashSet<string> _revoked = new();
    // Lobby messages forwarded before the match's first round (C3b): the fan-out sends them over
    // each observer's game's DirtySDK connection, from the first, once that game is ready.
    private readonly List<LobbyMessageSubPacket> _preMatchLobby = new();   // under _lock
    private int _preMatchCount;
    private readonly AutoResetEvent _wake = new(false);
    // Checkpoints received, for the tick thread's CheckpointCompare; the newest SNAP appended (its
    // whole frame) and its faceoff's record index.
    private readonly ConcurrentQueue<(byte[] Checkpoint, string Who)> _snaps = new();
    private volatile byte[]? _latestSnap;
    private uint _latestSnapX;
    private Thread? _fanOut;
    private volatile bool _closed, _closing;

    // null unless NHL_DEDICATED_OBSERVER_KEY is set: then the relay takes observers, at most
    // NHL_DEDICATED_OBSERVER_MAX at once (default 64: Blaze holds each game to its own cap).
    public static ObserverStream? Open(IPAddress bind, int port, ulong gameId, Stopwatch clock, TickLog? tickLog, string logScope)
    {
        var key = Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY");
        if (string.IsNullOrEmpty(key)) return null;
        int max = int.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_MAX"), out var m) && m > 0 ? m : 64;
        // A taken TCP port costs the observers, never the match.
        try { return new ObserverStream(key, bind, port, gameId, max, clock, tickLog, logScope); }
        catch (SocketException e)
        {
            Logger.Warn($"{logScope}Observers off: {e.Message}");
            return null;
        }
    }

    private ObserverStream(string key, IPAddress bind, int port, ulong gameId, int maxObservers, Stopwatch clock,
                           TickLog? tickLog, string logScope)
    {
        _key = key;
        _gameId = gameId;
        _maxObservers = maxObservers;
        _clock = clock;
        _tickLog = tickLog;
        _logScope = logScope;
        _spillPath = Path.Combine(Path.GetTempPath(), $"rinkside-observers-{gameId}-{port}-{Guid.NewGuid():N}.bin");
        _listener = new TcpListener(bind, port);
        _listener.Start();
        if (gameId != 0) Streams[gameId] = this;
    }

    public void Start()
    {
        new Thread(AcceptLoop) { IsBackground = true, Name = "ObserverAccept" }.Start();
        _fanOut = new Thread(FanOut) { IsBackground = true, Name = "ObserverFanOut" };
        _fanOut.Start();
    }

    // The observers that said a good hello and are still here (the same array until one comes or goes).
    public Observer[] Live() => _live;

    // One observer dropped since the last call (by Drop, a send error or its own close), for the
    // relay to forget its game's connection.
    public bool TryTakeGone(out Observer observer) => _gone.TryDequeue(out observer!);

    public void Drop(Observer observer, string why)
    {
        lock (_lock)
        {
            if (observer.GoneWhy is not null) return;
            observer.GoneWhy = why;
            _observers.Remove(observer);
            _live = _observers.ToArray();
        }
        Logger.Info($"Observer {observer} left: {why} (it sent {observer.Ignored} messages, dropped)");
        _tickLog?.Write(new { k = "observer", ev = "leave", name = observer.Name, why });
        try { observer.Socket.Close(); } catch (Exception) { }
        _gone.Enqueue(observer);
    }

    // Tick thread, once per tick after the round's frames: wakes the fan-out if anything is new.
    public void Kick()
    {
        while (_snaps.TryDequeue(out var snap)) _compare.Add(snap.Who, snap.Checkpoint, _clock.ElapsedMilliseconds);
        List<byte[]>? agreed = null;
        lock (_agreements)
            foreach (var a in _agreements)
                if (!a.Appended && Decide(a) is { } checkpoint)
                {
                    a.Appended = true;
                    (agreed ??= new()).Add(checkpoint);
                }
        foreach (var c in agreed ?? []) AppendSnap(c);
        _compare.Judge(PlayerCount?.Invoke() ?? 0, _clock.ElapsedMilliseconds);
        // With nobody watching the fan-out still has to move old blocks to the spill file, or the
        // log stays in memory for the whole match.
        bool spill = (Volatile.Read(ref _published) >> BlockShift) - Volatile.Read(ref _firstInMemory) >= MemoryBlocks;
        if ((_live.Length != 0 || spill) && Interlocked.Exchange(ref _dirty, 0) != 0) _wake.Set();
    }

    // Tick thread: a faceoff's checkpoint once the agreement decided it (Decide).
    private void AppendSnap(byte[] checkpoint)
    {
        uint x = BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(8));
        if (_closed || (_latestSnap is not null && x <= _latestSnapX)) return;
        var frame = new byte[5 + checkpoint.Length];
        BinaryPrimitives.WriteUInt32LittleEndian(frame, (uint)(1 + checkpoint.Length));
        frame[4] = SnapType;
        checkpoint.CopyTo(frame, 5);
        Append(frame);
        _latestSnapX = x;
        _latestSnap = frame;
        Logger.Info($"Observers: faceoff checkpoint for record {x} ({checkpoint.Length} bytes)");
        _tickLog?.Write(new { k = "observer", ev = "snap", x, bytes = checkpoint.Length });
    }

    // An observer's game is ready for its pre-match lobby.
    public void Wake() => _wake.Set();

    // One input round, as built for the players' CombinedInputs (tick thread).
    internal void Tick(uint n, bool catchUp, byte rosterVersion, List<Player> players, Dictionary<Player, PlayerInputSubPacket> inputs)
    {
        if (_closed) return;
        int size = 12;
        for (int i = 0; i < players.Count; i++) size += 4 + inputs[players[i]].Payload.Length;
        var frame = Scratch(size);
        WriteTickHead(frame, n, catchUp, rosterVersion, players.Count);
        int at = 12;
        for (int i = 0; i < players.Count; i++) at = WriteEntry(frame, at, players[i].Slot, inputs[players[i]]);
        Append(frame);
        Volatile.Write(ref _lastTick, n);
    }

    // The same from slot and input pairs (tests).
    public void Tick(uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        if (_closed) return;
        var frame = Scratch(TickSize(entries));
        WriteTick(frame, n, catchUp, rosterVersion, entries);
        Append(frame);
        Volatile.Write(ref _lastTick, n);
    }

    // A lobby message forwarded during the match (tick thread), in order with the TICK frames.
    public void Lobby(uint n, byte sender, byte[] payload)
    {
        if (_closed) return;
        var frame = Scratch(12 + payload.Length);
        WriteLobby(frame, n, sender, payload);
        Append(frame);
    }

    // A lobby message forwarded before the match (tick thread: only appends).
    public void PreMatchLobby(LobbyMessageSubPacket fragment)
    {
        lock (_lock)
        {
            _preMatchLobby.Add(fragment);
            Volatile.Write(ref _preMatchCount, _preMatchLobby.Count);
        }
        _dirty = 1;
    }

    // True once the match's first TICK round is in the log.
    public bool Ticking => Volatile.Read(ref _published) > 0;

    private Span<byte> Scratch(int size)
    {
        if (_scratch.Length < size) _scratch = new byte[Math.Max(size, _scratch.Length * 2)];
        return _scratch.AsSpan(0, size);
    }

    // Tick thread: copies the frame onto the end of the log and publishes it.
    private void Append(ReadOnlySpan<byte> frame)
    {
        long at = _length;
        int done = 0;
        while (done < frame.Length)
        {
            int b = (int)(at >> BlockShift), offset = (int)(at & (BlockSize - 1));
            var blocks = _blocks;
            if (b >= blocks.Length || blocks[b] is null) blocks = NewBlock(b);
            int n = Math.Min(frame.Length - done, BlockSize - offset);
            frame.Slice(done, n).CopyTo(blocks[b].AsSpan(offset, n));
            done += n;
            at += n;
        }
        _boundary[(int)((at - 1) >> BlockShift)] = at;
        _length = at;
        Volatile.Write(ref _published, at);
        _dirty = 1;
    }

    // Tick thread, once per 64 KB: the block at the write head (from the pool when one is free).
    private byte[]?[] NewBlock(int b)
    {
        lock (_blockLock)
        {
            var blocks = _blocks;
            if (b >= blocks.Length)
            {
                var bigger = new byte[]?[blocks.Length * 2];
                var bounds = new long[bigger.Length];
                Array.Copy(blocks, bigger, blocks.Length);
                Array.Copy(_boundary, bounds, blocks.Length);
                // Boundaries first: a reader that sees the bigger block array finds them.
                _boundary = bounds;
                _blocks = bigger;
                blocks = bigger;
            }
            blocks[b] ??= _pool.TryDequeue(out var reused) ? reused : new byte[BlockSize];
            return blocks;
        }
    }

    public static byte[] TickFrame(uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        var frame = new byte[TickSize(entries)];
        WriteTick(frame, n, catchUp, rosterVersion, entries);
        return frame;
    }

    private static int TickSize(IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        int size = 12;
        for (int i = 0; i < entries.Count; i++) size += 4 + entries[i].Input.Payload.Length;
        return size;
    }

    private static void WriteTick(Span<byte> frame, uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        WriteTickHead(frame, n, catchUp, rosterVersion, entries.Count);
        int at = 12;
        for (int i = 0; i < entries.Count; i++) at = WriteEntry(frame, at, entries[i].Slot, entries[i].Input);
    }

    private static void WriteTickHead(Span<byte> frame, uint n, bool catchUp, byte rosterVersion, int count)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(frame, (uint)(frame.Length - 4));
        frame[4] = TickType;
        BinaryPrimitives.WriteUInt32LittleEndian(frame[5..], n);
        frame[9] = (byte)(catchUp ? 1 : 0);
        frame[10] = rosterVersion;
        frame[11] = (byte)count;
    }

    private static int WriteEntry(Span<byte> frame, int at, byte slot, PlayerInputSubPacket input)
    {
        frame[at] = slot;
        frame[at + 1] = (byte)input.InputKind;
        BinaryPrimitives.WriteUInt16LittleEndian(frame[(at + 2)..], (ushort)input.Payload.Length);
        input.Payload.CopyTo(frame[(at + 4)..]);
        return at + 4 + input.Payload.Length;
    }

    public static byte[] LobbyFrame(uint n, byte sender, byte[] payload)
    {
        var frame = new byte[12 + payload.Length];
        WriteLobby(frame, n, sender, payload);
        return frame;
    }

    private static void WriteLobby(Span<byte> frame, uint n, byte sender, byte[] payload)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(frame, (uint)(frame.Length - 4));
        frame[4] = LobbyType;
        BinaryPrimitives.WriteUInt32LittleEndian(frame[5..], n);
        frame[9] = sender;
        BinaryPrimitives.WriteUInt16LittleEndian(frame[10..], (ushort)payload.Length);
        payload.CopyTo(frame[12..]);
    }

    public static byte[] LiveFrame(uint n)
    {
        var frame = new byte[9];
        WriteLive(frame, n);
        return frame;
    }

    private static void WriteLive(Span<byte> frame, uint n)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(frame, 5);
        frame[4] = LiveType;
        BinaryPrimitives.WriteUInt32LittleEndian(frame[5..], n);
    }

    // At the relay's end: what is not sent yet gets up to 2 s, then every stream closes.
    public void Close()
    {
        _closing = true;
        try { _listener.Stop(); } catch (SocketException) { }
        Streams.TryRemove(new KeyValuePair<ulong, ObserverStream>(_gameId, this));
        _wake.Set();
        _fanOut?.Join(3000);
        _closed = true;
        foreach (var o in _live) Drop(o, "the relay stopped");
        _spill?.Dispose();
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
            if (hello == "RSC1 1" || hello == "RSC1 2")
            {
                await TakeSnap(tcp, stream, peer, buffer.AsMemory(end + 1, length - end - 1), agree: hello == "RSC1 2");
                return;
            }
            string name = "";
            var why = !hello.StartsWith("RSOBS 1 ") ? "bad-token"
                : ObserverToken.Check(_key, hello["RSOBS 1 ".Length..], _gameId, DateTimeOffset.UtcNow.ToUnixTimeSeconds(), out name);
            lock (_lock)
            {
                if (why is null && _revoked.Contains(name)) why = "expired";
                // ponytail: two hellos at once may both pass this by one; Blaze holds the real cap.
                if (why is null && (_observers.Count(o => o.Name != name) >= _maxObservers || _closing)) why = "full";
            }
            if (why is not null) { await Refuse(tcp, peer, why); return; }
            // OK goes out before the fan-out knows it, so it is the first thing on the stream; then
            // the newest checkpoint, so a joiner knows at once which faceoff to start at.
            await stream.WriteAsync("OK\n"u8.ToArray());
            if (_latestSnap is { } snap) await stream.WriteAsync(snap);
            var socket = tcp.Client;
            socket.SendBufferSize = SocketBuffer;
            socket.Blocking = false;   // the fan-out never waits on a full socket
            observer = new Observer(peer, name, socket, _clock.ElapsedMilliseconds);
            Observer? replaced;
            lock (_lock)
            {
                replaced = _observers.Find(o => o.Name == name);
                _observers.Add(observer);
                _live = _observers.ToArray();
            }
            // One stream per token: a reconnect replaces the old one, and one token cannot fill every slot.
            if (replaced is not null) Drop(replaced, "its token opened a new stream");
            Logger.Info($"Observer {observer} joined ({Volatile.Read(ref _published)} bytes to catch up)");
            _tickLog?.Write(new { k = "observer", ev = "join", name });
            try { Hello?.Invoke(_gameId, name, peer); }
            catch (Exception e) { Logger.Warn($"observer hello handler: {e.Message}"); }
            _wake.Set();

            // It sends nothing after the hello: a byte or its close ends it.
            if (length > end + 1) { Drop(observer, "sent bytes after its hello"); return; }
            int more = await socket.ReceiveAsync(new Memory<byte>(new byte[1]), SocketFlags.None);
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

    // A player's faceoff checkpoint, after its hello ("RSC1 1"): u32 length, then the checkpoint;
    // `early` is what came with the hello. Answered "OK\n" once queued, or refused. Players behind
    // one NAT share an address, so an address is a player's only as far as its vote goes: each
    // checkpoint is a vote for its faceoff (Vote), an address having one per player at it (SlotsAt).
    //
    // "RSC1 2" (faceoff agreement, online/client/diagnostics/c1_capture.cpp): the answer is "C1 <length>\n" and
    // the checkpoint (take tick and archive) more than half the players' copies sent for that
    // faceoff, which every copy then loads, so all copies restore the same archive even where
    // in-place patches during the stoppage made theirs differ (prod 2026-11-11: two copies'
    // archives differed at the opening faceoff in 6 of ~27 games). With no majority once every
    // player voted or AgreeWaitMs after the faceoff's first vote, the first checkpoint taken for it
    // (Decide). The answer is kept, so every copy gets the same one, and it is the faceoff's SNAP. The first upload used to
    // decide alone, so one modified client could have every copy load its archive; now it does
    // only where the players' copies find no majority.
    //
    // A copy whose own take tick, archive and height scales are the answer's gets "SAME\n"
    // instead of the ~20 KB checkpoint back (an older client reads any answer but "C1" as "keep
    // your own", which is the same thing). The faceoff's restore waits on this exchange on the sim
    // thread, so each round trip saved is a shorter hitch at every faceoff (prod 2026-12-14: 342 ms
    // median, 523 ms p90, about four round trips; issue #367).
    private async Task TakeSnap(TcpClient tcp, NetworkStream stream, IPAddress peer, Memory<byte> early, bool agree = false)
    {
        if (IsPlayer?.Invoke(peer) != true) { await Refuse(tcp, peer, "not-a-player"); return; }
        using var timeout = new CancellationTokenSource(HelloTimeoutMs);
        var head = new byte[4];
        int got = Math.Min(4, early.Length);
        early[..got].CopyTo(head);
        await stream.ReadExactlyAsync(head.AsMemory(got), timeout.Token);
        int size = BinaryPrimitives.ReadInt32LittleEndian(head);
        if (size < 12 || size > SnapLimit) { await Refuse(tcp, peer, "bad-size"); return; }
        var checkpoint = new byte[size];
        int have = Math.Min(size, early.Length - got);
        early.Slice(got, have).CopyTo(checkpoint);
        await stream.ReadExactlyAsync(checkpoint.AsMemory(have), timeout.Token);
        if (!checkpoint.AsSpan(0, 4).SequenceEqual("RSC1"u8)) { await Refuse(tcp, peer, "bad-checkpoint"); return; }
        _snaps.Enqueue((checkpoint, PlayersAt?.Invoke(peer) ?? peer.ToString()));
        var agreement = Vote(peer, checkpoint);
        byte[]? agreed = null;
        // Decided at the latest AgreeWaitMs after the faceoff's first vote, so at most that long after ours.
        if (agree && BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(4)) == 2)
            while ((agreed = Decided(agreement)) is null && !_closing)
                await Task.WhenAny(agreement.Done.Task, Task.Delay(10));
        if (agreed is not null && SameLoad(agreed, checkpoint))
        {
            await stream.WriteAsync("SAME\n"u8.ToArray());
        }
        else if (agreed is not null)
        {
            await stream.WriteAsync(Encoding.ASCII.GetBytes($"C1 {agreed.Length}\n"));
            await stream.WriteAsync(agreed);
        }
        else
        {
            await stream.WriteAsync("OK\n"u8.ToArray());
        }
        tcp.Close();
    }

    // Under the game's own wait (kAgreeWaitMs, 1.5 s per receive) with room for the transfer.
    private const int AgreeWaitMs = 1000;

    // One faceoff is its ordinal (SitcomData+0x44), not X: local queue removals and the producer
    // sequence can differ during presentations, so copies take the same faceoff at different X
    // (their own X stays in the checkpoint for spectators). The ordinal starts over every period,
    // so a vote joins a faceoff only with X within FaceoffMaxApart records of its first: copies
    // take one faceoff within a few dozen records of each other, the same ordinal of the next
    // period comes a period later. Keyed by the ordinal alone, the first faceoff after each
    // intermission got the 1st period's opening checkpoint and every copy loaded it: period, score
    // and clock back to the start (prod 2026-11-27, 0.31.5 and 0.31.6). A checkpoint without an
    // ordinal (not version 2) is its X's alone.
    private const uint FaceoffMaxApart = 1800;  // records (33.3 ms): 60 s
    //
    // Within that window the ordinal alone still let one faceoff answer a later one: overtime's
    // faceoffs and the shootout's attempts restore milestones seconds apart with ordinals that
    // repeat, so a shootout attempt got the decided checkpoint of an overtime faceoff (or of an
    // earlier attempt) and every copy went back to it, score and stats included, while the
    // commentary (not in the archive) carried on (issue #368, ranked Versus, 0.33.5). A vote
    // therefore joins a faceoff only with the same take tick (mgr+0xC, the tick its milestone was
    // taken): copies of one faceoff share it (every agreement in the 2026-12-14 reports did),
    // two milestones never do. Copies whose take ticks differ were apart before this faceoff and
    // loading another's archive never brought them back (opening-faceoff C-pick notes).

    // The votes on one faceoff's checkpoint, in arrival order. Under lock (_agreements).
    private sealed class Agreement
    {
        public required uint? Ordinal;
        public required uint? TakeTick;
        public required uint X;    // the first vote's
        public readonly List<(IPAddress From, string Key, byte[] Checkpoint)> Votes = new();
        public long FirstMs;
        public byte[]? Decided;
        public bool Appended;      // in the log as its SNAP (Kick)
        // Set once Decided is, so a waiting copy answers at once rather than at its next poll.
        public readonly TaskCompletionSource Done = new(TaskCreationOptions.RunContinuationsAsynchronously);
    }

    // The 32 newest faceoffs, oldest out first (not the smallest X: forged large ones would push
    // every real one out).
    private readonly List<Agreement> _agreements = new();

    private Agreement Vote(IPAddress from, byte[] checkpoint)
    {
        var key = VoteKey(checkpoint);
        uint x = BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(8));
        bool v2 = checkpoint.Length >= 32 && BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(4)) == 2;
        uint? ordinal = v2 ? BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(20)) : null;
        uint? takeTick = v2 ? BinaryPrimitives.ReadUInt32LittleEndian(checkpoint.AsSpan(16)) : null;
        lock (_agreements)
        {
            var a = _agreements.FindLast(g => g.Ordinal == ordinal && g.TakeTick == takeTick &&
                (ordinal is null ? g.X == x : Apart(g.X, x) <= FaceoffMaxApart));
            if (a is null)
            {
                _agreements.Add(a = new Agreement
                {
                    Ordinal = ordinal, TakeTick = takeTick, X = x, FirstMs = _clock.ElapsedMilliseconds,
                });
                if (_agreements.Count > 32) _agreements.RemoveAt(0);
            }
            if (a.Decided is null && a.Votes.Count(v => v.From.Equals(from)) < Math.Max(1, SlotsAt?.Invoke(from) ?? 1))
                a.Votes.Add((from, key, checkpoint));
            return a;
        }
    }

    private static uint Apart(uint a, uint b) => a > b ? a - b : b - a;

    // Under lock (_agreements). The faceoff's answer, kept once there is one so every copy gets the
    // same: the checkpoint more than half the match's players sent; failing that, once every player
    // voted or AgreeWaitMs after the first vote, the first checkpoint taken for it, as before
    // majorities (a split 2-player match is still healed).
    // ponytail: with no majority the first uploader decides, so a player that uploads a faceoff
    // before anyone else can still choose it (always so in a 2-player match); only an archive the
    // relay can check itself would close that.
    private byte[]? Decide(Agreement a)
    {
        if (a.Decided is not null) return a.Decided;
        if (a.Votes.Count == 0) return null;
        int players = Math.Max(1, PlayerCount?.Invoke() ?? 0);
        var best = a.Votes.GroupBy(v => v.Key).MaxBy(g => g.Count())!;
        // Votes still to come could only make a majority for another checkpoint if that one's votes
        // plus all of them exceeded half; when they cannot, the answer is the first vote's whatever
        // comes, so it is given now. In a 2-player match that is always so: the first copy at the
        // restore used to wait for the other's vote (up to AgreeWaitMs, a whole second when the
        // copies reached the faceoff apart) for an answer that was its own (issue #367).
        int remaining = Math.Max(0, players - a.Votes.Count);
        var firstKey = a.Votes[0].Key;
        int otherBest = a.Votes.Where(v => v.Key != firstKey).GroupBy(v => v.Key)
            .Select(g => g.Count()).DefaultIfEmpty(0).Max();
        if (best.Count() * 2 > players) a.Decided = best.First().Checkpoint;
        else if (a.Votes.Count >= players || (otherBest + remaining) * 2 <= players ||
                 _clock.ElapsedMilliseconds - a.FirstMs >= AgreeWaitMs)
            a.Decided = a.Votes[0].Checkpoint;
        else return null;
        a.Votes.Clear();
        a.Done.TrySetResult();
        return a.Decided;
    }

    // Whether a copy that sent `own` loads exactly `agreed` already: the same take tick, archive
    // and height-scale trailer (what c1_capture.cpp takes from an answer). False when either does
    // not parse.
    private static bool SameLoad(byte[] agreed, byte[] own)
    {
        if (ReferenceEquals(agreed, own)) return true;
        var a = LoadedParts(agreed);
        var b = LoadedParts(own);
        return a is not null && b is not null && a.AsSpan().SequenceEqual(b);
    }

    // Take tick + archive + everything after the controllers (the scales trailer). Null when
    // CheckpointCompare cannot parse it.
    private static byte[]? LoadedParts(byte[] checkpoint)
    {
        var parts = CheckpointCompare.Parts(checkpoint, out _, out int end);
        if (parts is null || end > checkpoint.Length) return null;
        return parts.Where(p => p.Name is "take tick" or "archive").SelectMany(p => p.Bytes)
            .Concat(checkpoint.Skip(end)).ToArray();
    }

    private byte[]? Decided(Agreement a)
    {
        lock (_agreements) return Decide(a);
    }

    // What a copy loads from the answer (c1_capture.cpp): the take tick and the archive. The
    // whole checkpoint when it is not one CheckpointCompare can parse.
    private static string VoteKey(byte[] checkpoint)
    {
        var parts = CheckpointCompare.Parts(checkpoint, out _);
        var loaded = parts is null ? checkpoint
            : parts.Where(p => p.Name is "take tick" or "archive").SelectMany(p => p.Bytes).ToArray();
        return Convert.ToHexString(SHA256.HashData(loaded));
    }

    private static async Task Refuse(TcpClient tcp, IPAddress peer, string why)
    {
        Logger.Info($"Observer stream from {peer} refused: {why}");
        try { await tcp.GetStream().WriteAsync(Encoding.ASCII.GetBytes($"NO {why}\n")); } catch (Exception) { }
        tcp.Close();
    }

    // One thread for every observer of this relay. It sleeps until the tick thread has something
    // new (at most once a tick), and otherwise once a second (LIVE, the lateness rule); with no
    // observers it sleeps until one comes.
    private void FanOut()
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        long closeBy = 0;
        while (true)
        {
            _wake.WaitOne(_closing ? 50 : _live.Length == 0 ? Timeout.Infinite : 1000);
            long now = _clock.ElapsedMilliseconds;
            if (_closing && closeBy == 0) closeBy = now + 2000;
            long end = Volatile.Read(ref _published);
            bool again = false, done = true;
            var live = _live;
            for (int i = 0; i < live.Length; i++)
            {
                var o = live[i];
                if (o.GoneWhy is not null) continue;
                try
                {
                    SendLobby(o);
                    again |= Pump(o, end, now);
                }
                catch (Exception e) when (e is SocketException or ObjectDisposedException or IOException or InvalidOperationException)
                {
                    Drop(o, "send failed: " + e.Message);
                    continue;
                }
                if (o.Cursor < end || o.LiveLeft > 0) done = false;
                Late(o, end, now);
            }
            Spill(end);
            if (_closing && (done || now >= closeBy)) return;
            if (again) _wake.Set();
        }
    }

    // Sends what it can of the log from the observer's cursor (LIVE frames on frame boundaries,
    // about once a second). True when it read the spill file and wants another turn at once.
    private bool Pump(Observer o, long end, long now)
    {
        if (o.LiveLeft > 0 && !SendLive(o)) return false;
        while (true)
        {
            if (o.Cursor >= o.ChunkEnd)
            {
                // On a frame boundary. Also during a joiner's catch-up: LIVE tells it how far to go.
                if (end > 0 && now - o.LiveAtMs >= 1000)
                {
                    o.LiveAtMs = now;
                    WriteLive(o.LiveBuffer, Volatile.Read(ref _lastTick));
                    o.LiveLeft = o.LiveBuffer.Length;
                    if (!SendLive(o)) return false;
                }
                if (o.Cursor >= end) return false;
                long stop = end, want = o.Cursor + SendChunk;
                if (want < end)
                {
                    var bounds = _boundary;
                    int b = (int)(want >> BlockShift);
                    long e = b < bounds.Length ? bounds[b] : 0;
                    if (e > o.Cursor && e < end) stop = e;
                }
                o.ChunkEnd = stop;
            }
            // Straight from the blocks; a block already in the spill file is read back first.
            _segments.Clear();
            var blocks = _blocks;
            long at = o.Cursor;
            bool fromFile = false;
            while (at < o.ChunkEnd)
            {
                int b = (int)(at >> BlockShift), offset = (int)(at & (BlockSize - 1));
                int n = (int)Math.Min(BlockSize - offset, o.ChunkEnd - at);
                var block = blocks[b];
                if (block is null)
                {
                    if (_segments.Count > 0) break;
                    RandomAccess.Read(_spill!, _fileChunk.AsSpan(0, n), ((long)b << BlockShift) + offset);
                    _segments.Add(new ArraySegment<byte>(_fileChunk, 0, n));
                    at += n;
                    fromFile = true;
                    break;
                }
                _segments.Add(new ArraySegment<byte>(block, offset, n));
                at += n;
            }
            int sent = o.Socket.Send(_segments, SocketFlags.None, out var error);
            if (error is not (SocketError.Success or SocketError.WouldBlock)) throw new SocketException((int)error);
            o.Cursor += sent;
            if (o.Cursor < at) return false;    // its socket is full: the next wake goes on
            if (fromFile) return true;          // more from the file, after the others had a turn
        }
    }

    private static bool SendLive(Observer o)
    {
        int sent = o.Socket.Send(o.LiveBuffer, o.LiveBuffer.Length - o.LiveLeft, o.LiveLeft, SocketFlags.None, out var error);
        if (error is not (SocketError.Success or SocketError.WouldBlock)) throw new SocketException((int)error);
        o.LiveLeft -= sent;
        return o.LiveLeft == 0;
    }

    // An observer that stays behind is dropped: 30 s once it has caught up, 5 min for a joiner's
    // first catch-up (the match so far).
    private void Late(Observer o, long end, long now)
    {
        if (o.Cursor >= end && o.LiveLeft == 0)
        {
            o.BehindSinceMs = -1;
            o.CaughtUp = true;
            return;
        }
        if (o.BehindSinceMs < 0) o.BehindSinceMs = now;
        if (_closing) return;
        if (o.CaughtUp ? now - o.BehindSinceMs > QueueLimitMs : now - o.JoinedMs > BacklogMs)
            Drop(o, o.CaughtUp ? $"its stream fell {QueueLimitMs / 1000} s behind" : "its catch-up took too long");
    }

    // The lobby so far to the observer's game, once that is ready for it (C3b; LobbyReady). Never
    // under _lock while sending: the tick thread holds lock (observer) and then takes _lock.
    private void SendLobby(Observer o)
    {
        if (o.Connection is null || !o.LobbyReady || o.LobbySent >= Volatile.Read(ref _preMatchCount)) return;
        bool first = o.LobbySent == 0;
        _lobbyCopy.Clear();
        lock (_lock)
            for (int i = o.LobbySent; i < _preMatchLobby.Count; i++) _lobbyCopy.Add(_preMatchLobby[i]);
        foreach (var fragment in _lobbyCopy)
        {
            lock (o) o.Connection!.Send([fragment]);
            o.LobbySent++;
        }
        if (first) Logger.Info($"Observer {o}: the pre-match lobby so far went to its game ({_lobbyCopy.Count} fragments)");
    }

    // Past MemoryBlocks, the oldest whole blocks go to the spill file (one positional 64 KB write
    // each, from this thread) and back to the pool for the tick thread.
    private void Spill(long end)
    {
        int head = (int)(end >> BlockShift);
        while (!_spillFailed && head - _firstInMemory >= MemoryBlocks)
        {
            int b = _firstInMemory;
            var block = _blocks[b]!;
            try
            {
                _spill ??= File.OpenHandle(_spillPath, FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None, FileOptions.DeleteOnClose);
                RandomAccess.Write(_spill, block, (long)b << BlockShift);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                // The log then stays in memory; the match goes on either way.
                Logger.Warn($"Observers: spill file failed ({e.Message}); the frame log stays in memory");
                _spillFailed = true;
                return;
            }
            lock (_blockLock) _blocks[b] = null;
            _pool.Enqueue(block);
            _firstInMemory++;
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
        // A LOBBY frame's length is 16 bits; a message that outgrows it is no real one: dropped.
        if (body.Count > ushort.MaxValue)
        {
            _open.Remove(sender);
            return [];
        }
        if (fullSize > 0 && fragment.Length >= fullSize) return [];
        _open.Remove(sender);
        return [body.ToArray()];
    }
}
