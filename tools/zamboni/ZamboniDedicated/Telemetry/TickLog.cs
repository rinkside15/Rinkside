using System.Buffers;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Text;
using System.Text.Json;
using ZamboniDedicated.Protocol.Packets;

namespace ZamboniDedicated.Telemetry;

// The tick log: what the relay received and sent in one match, for replays, referee rebuilds
// and debugging. JSON lines, one file per match: <dir>/tick-<game>-<utc start>-<port>.jsonl.
// Every line has "t" (ms on the relay's clock) and "k" (its kind):
//   setup   game, port, max (players), tps, unix_ms (wall clock at t = 0); always the first line
//   join    slot, shared_address (other players on the same address)
//   leave   slot, why
//   roster  v (roster version), mask (slots in it), as sent to everyone
//   lobby   slot (sender), seq (its packet sequence), n (forwarding order), p (bytes, base64)
//   ready   slot;  start: every player is ready;  play: the first sync record came in
//   tick    n (relay tick number), cu (1: a catch-up tick), rv (roster version), e (one entry per
//           player: s slot, k input kind, c the consumed count sent to that player, p payload
//           base64). Ticks with nothing sent (no one's input for 4 ticks) leave a jump in n.
//   end     dropped (lines lost because the writer fell behind)
// NHL_DEDICATED_TICKLOG=<dir> turns it on (default off). NHL_DEDICATED_TICKLOG_SAMPLE (0-1,
// default 1) logs that share of matches. NHL_DEDICATED_TICKLOG_DAYS (default 14): older logs
// are deleted as a new one starts. The tick thread only queues; a thread of the log's own
// writes, and lines past MaxQueued are dropped and counted, so the tick never waits on a disk.
public sealed class TickLog
{
    public readonly record struct Entry(byte S, byte K, byte C, byte[] P);

    // One round's line: the tick thread fills a pooled one (no allocation once warm), the writer
    // thread formats it exactly as JsonSerializer formatted the anonymous object it replaces
    // ({k, n, cu, rv, e: [{s, k, c, p}]}, same writer, same encoder) and gives it back.
    public sealed class TickLine
    {
        public long N;
        public bool CatchUp;
        public byte Rv;
        public int Count;
        public Entry[] E = new Entry[12];

        public void Add(Entry entry)
        {
            if (Count == E.Length) Array.Resize(ref E, E.Length * 2);
            E[Count++] = entry;
        }
    }

    private readonly ConcurrentQueue<TickLine> _pool = new();
    private readonly ArrayBufferWriter<byte> _buffer = new(4096);

    public const int MaxQueued = 8192;
    private static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };

    private readonly ConcurrentQueue<(double T, object Line)> _queue = new();
    private readonly Stopwatch _clock;
    private readonly string _dir;
    private readonly int _retentionDays;
    private readonly Thread _writer;
    private volatile bool _closing;
    private volatile bool _failed;
    private long _dropped;
    public string Path { get; }
    public string? Error { get; private set; }
    public long Dropped => Interlocked.Read(ref _dropped);

    public static TickLog? Open(ulong game, int port, int maxClients, int ticksPerSecond, Stopwatch clock)
    {
        var dir = Environment.GetEnvironmentVariable("NHL_DEDICATED_TICKLOG");
        double sample = double.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_TICKLOG_SAMPLE"),
            System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var s) ? s : 1;
        int days = int.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_TICKLOG_DAYS"), out var d) ? d : 14;
        if (string.IsNullOrEmpty(dir) || Random.Shared.NextDouble() >= sample) return null;
        return new TickLog(dir, days, game, port, maxClients, ticksPerSecond, clock);
    }

    public TickLog(string dir, int retentionDays, ulong game, int port, int maxClients, int ticksPerSecond, Stopwatch clock)
    {
        _dir = dir;
        _retentionDays = retentionDays;
        _clock = clock;
        Path = System.IO.Path.Combine(dir, $"tick-{game}-{DateTime.UtcNow:yyyyMMdd-HHmmss}-{port}.jsonl");
        Write(new { k = "setup", game, port, max = maxClients, tps = ticksPerSecond,
                    unix_ms = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() - clock.ElapsedMilliseconds });
        _writer = new Thread(WriteLoop) { IsBackground = true, Name = "TickLog" };
        _writer.Start();
    }

    // Any line: an object with "k" and its fields.
    public void Write(object line)
    {
        if (_closing || _failed || _queue.Count >= MaxQueued)
        {
            Interlocked.Increment(ref _dropped);
            if (line is TickLine dropped) _pool.Enqueue(dropped);
        }
        else _queue.Enqueue((Math.Round(_clock.Elapsed.TotalMilliseconds, 1), line));
    }

    public TickLine Rent(long n, bool catchUp, byte rosterVersion)
    {
        var line = _pool.TryDequeue(out var reused) ? reused : new TickLine();
        line.N = n;
        line.CatchUp = catchUp;
        line.Rv = rosterVersion;
        line.Count = 0;
        return line;
    }

    public void Tick(TickLine line) => Write(line);

    // The line's JSON, byte for byte what JsonSerializer.Serialize(new { k = "tick", n, cu, rv,
    // e = entries }, Json) wrote (tools/test_server_perf.cs checks it).
    public static string Format(TickLine line, ArrayBufferWriter<byte> buffer)
    {
        buffer.Clear();
        using (var json = new Utf8JsonWriter(buffer))
        {
            json.WriteStartObject();
            json.WriteString("k", "tick");
            json.WriteNumber("n", line.N);
            json.WriteNumber("cu", line.CatchUp ? 1 : 0);
            json.WriteNumber("rv", line.Rv);
            json.WriteStartArray("e");
            for (int i = 0; i < line.Count; i++)
            {
                var e = line.E[i];
                json.WriteStartObject();
                json.WriteNumber("s", e.S);
                json.WriteNumber("k", e.K);
                json.WriteNumber("c", e.C);
                if (e.P is null) json.WriteNull("p");
                else json.WriteBase64String("p", e.P);
                json.WriteEndObject();
            }
            json.WriteEndArray();
            json.WriteEndObject();
        }
        return Encoding.UTF8.GetString(buffer.WrittenSpan);
    }

    // What the line of the old Tick(n, catchUp, rv, entries) serialized to (the test's reference).
    public static string Reference(long n, bool catchUp, byte rosterVersion, Entry[] entries) =>
        JsonSerializer.Serialize(new { k = "tick", n, cu = catchUp ? 1 : 0, rv = rosterVersion, e = entries }, Json);

    public static byte[] Bytes(ISubPacket subPacket)
    {
        var bytes = new byte[subPacket.EncodedSize];
        subPacket.Encode(bytes, out int written);
        return bytes[..written];
    }

    // The end line goes last, and is on disk when this returns: a managed relay exits right
    // after it stops, which would kill the (background) writer with lines still queued.
    public void Close()
    {
        if (_closing) return;
        _queue.Enqueue((Math.Round(_clock.Elapsed.TotalMilliseconds, 1), new { k = "end", dropped = Dropped }));
        _closing = true;
        _writer.Join(TimeSpan.FromSeconds(1));
    }

    private void WriteLoop()
    {
        try
        {
            Directory.CreateDirectory(_dir);
            DeleteOld();
            using var writer = new StreamWriter(Path, false, new UTF8Encoding(false));
            while (true)
            {
                // Read before draining: a line queued before Close is still written.
                bool closing = _closing;
                while (_queue.TryDequeue(out var item))
                {
                    string json;
                    if (item.Line is TickLine tick)
                    {
                        json = Format(tick, _buffer);
                        _pool.Enqueue(tick);
                    }
                    else json = JsonSerializer.Serialize(item.Line, Json);
                    writer.Write("{\"t\":");
                    writer.Write(item.T.ToString(System.Globalization.CultureInfo.InvariantCulture));
                    writer.Write(',');
                    writer.Write(json.AsSpan(1));
                    writer.Write('\n');
                }
                writer.Flush();
                if (closing) return;
                Thread.Sleep(100);
            }
        }
        catch (Exception e)
        {
            Error = e.Message;
            _failed = true;
            while (_queue.TryDequeue(out _)) Interlocked.Increment(ref _dropped);
        }
    }

    private void DeleteOld()
    {
        // Under a day would delete the open logs of matches still running.
        var cutoff = DateTime.UtcNow.AddDays(-Math.Max(_retentionDays, 1));
        foreach (var file in Directory.EnumerateFiles(_dir, "tick-*.jsonl"))
        {
            try { if (File.GetLastWriteTimeUtc(file) < cutoff) File.Delete(file); }
            catch (IOException) { }   // locked or gone: leave it, the log itself goes on
        }
    }
}
