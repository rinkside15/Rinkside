using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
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

    internal readonly TcpClient Tcp;
    internal readonly ConcurrentQueue<(long Ms, byte[] Bytes)> Queue = new();
    internal readonly SemaphoreSlim Signal = new(0);
    internal volatile string? GoneWhy;

    internal Observer(IPAddress address, string name, TcpClient tcp)
    {
        Address = address;
        Name = name;
        Tcp = tcp;
    }

    public override string ToString() => $"[{Name}][{Endpoint?.ToString() ?? Address.ToString()}]";
}

// The observers' input stream: TCP on the relay's UDP port number. The observer opens with
// "RSOBS 1 <token>\n" and gets "OK\n" (or "NO <why>\n" and a close), then a TICK frame per input
// round from the first round of the match on: u32 length (of what follows), u8 type 1, u32 relay
// tick, u8 flags (bit 0: catch-up), u8 roster version, u8 count, then per connected player in
// slot order u8 slot, u8 input kind, u16 length, the input. Little-endian.
public sealed class ObserverStream
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public const int MaxObservers = 4;
    private const int HelloLimit = 512;
    private const int HelloTimeoutMs = 5000;
    private const int QueueLimitMs = 30000;
    public const byte TickType = 1;

    private readonly string _key;
    private readonly ulong _gameId;
    private readonly TcpListener _listener;
    private readonly Stopwatch _clock;
    private readonly TickLog? _tickLog;
    private readonly string _logScope;
    private readonly object _lock = new();
    // ponytail: every frame of the match in memory (about 6 KB/s for 2 players) for late
    // connects; cap it when matches run past an hour.
    private readonly List<byte[]> _frames = new();
    private readonly List<Observer> _observers = new();
    private volatile bool _closed;

    // null unless NHL_DEDICATED_OBSERVER_KEY is set: then the relay takes observers.
    public static ObserverStream? Open(IPAddress bind, int port, ulong gameId, Stopwatch clock, TickLog? tickLog, string logScope)
    {
        var key = Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY");
        if (string.IsNullOrEmpty(key)) return null;
        // A taken TCP port costs the observers, never the match.
        try { return new ObserverStream(key, bind, port, gameId, clock, tickLog, logScope); }
        catch (SocketException e)
        {
            Logger.Warn($"{logScope}Observers off: TCP port {port} unavailable ({e.SocketErrorCode})");
            return null;
        }
    }

    private ObserverStream(string key, IPAddress bind, int port, ulong gameId, Stopwatch clock, TickLog? tickLog, string logScope)
    {
        _key = key;
        _gameId = gameId;
        _clock = clock;
        _tickLog = tickLog;
        _logScope = logScope;
        _listener = new TcpListener(bind, port);
        _listener.Start();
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
        observer.Signal.Release();
        try { observer.Tcp.Close(); } catch (Exception) { }
    }

    // One input round, as built for the players' CombinedInputs (tick thread: only queues).
    public void Tick(uint n, bool catchUp, byte rosterVersion, IReadOnlyList<(byte Slot, PlayerInputSubPacket Input)> entries)
    {
        var frame = TickFrame(n, catchUp, rosterVersion, entries);
        long now = _clock.ElapsedMilliseconds;
        List<Observer> late = new();
        lock (_lock)
        {
            _frames.Add(frame);
            foreach (var o in _observers)
            {
                if (o.GoneWhy is not null) continue;
                if (o.Queue.TryPeek(out var head) && now - head.Ms > QueueLimitMs) { late.Add(o); continue; }
                o.Queue.Enqueue((now, frame));
                o.Signal.Release();
            }
        }
        foreach (var o in late) Drop(o, $"its stream fell {QueueLimitMs / 1000} s behind");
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

    // At the relay's end: what is queued goes out (up to a second), then every stream closes.
    public void Close()
    {
        _closed = true;
        _listener.Stop();
        var deadline = _clock.ElapsedMilliseconds + 1000;
        foreach (var o in Live())
        {
            while (!o.Queue.IsEmpty && o.GoneWhy is null && _clock.ElapsedMilliseconds < deadline) Thread.Sleep(10);
            Drop(o, "the relay stopped");
        }
    }

    private void AcceptLoop()
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        Logger.Info($"Observers: listening on TCP {_listener.LocalEndpoint}");
        while (!_closed)
        {
            TcpClient tcp;
            try { tcp = _listener.AcceptTcpClient(); }
            catch (Exception) { return; }
            _ = Task.Run(() => Serve(tcp));
        }
    }

    private async Task Serve(TcpClient tcp)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        var peer = ((IPEndPoint)tcp.Client.RemoteEndPoint!).Address;
        if (peer.IsIPv4MappedToIPv6) peer = peer.MapToIPv4();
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
            lock (_lock)
            {
                if (why is null && _observers.Count(o => o.GoneWhy is null) >= MaxObservers) why = "full";
                if (why is null && !_closed)
                {
                    // OK and the match so far go out first, in order, before any live frame.
                    observer = new Observer(peer, name, tcp);
                    long now = _clock.ElapsedMilliseconds;
                    observer.Queue.Enqueue((now, "OK\n"u8.ToArray()));
                    foreach (var frame in _frames) observer.Queue.Enqueue((now, frame));
                    observer.Signal.Release(_frames.Count + 1);
                    _observers.Add(observer);
                }
            }
            if (observer is null) { await Refuse(tcp, peer, why ?? "full"); return; }
            Logger.Info($"Observer {observer} joined ({observer.Queue.Count - 1} frames to catch up)");
            _tickLog?.Write(new { k = "observer", ev = "join", name });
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

    private void WriteLoop(Observer observer)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        try
        {
            var stream = observer.Tcp.GetStream();
            while (true)
            {
                observer.Signal.Wait();
                if (observer.GoneWhy is not null) return;
                if (!observer.Queue.TryPeek(out var item)) continue;
                stream.Write(item.Bytes);
                observer.Queue.TryDequeue(out _);
            }
        }
        catch (Exception e)
        {
            Drop(observer, "write failed: " + e.Message);
        }
    }
}
