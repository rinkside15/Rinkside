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
        if (_closing || _failed || _queue.Count >= MaxQueued) Interlocked.Increment(ref _dropped);
        else _queue.Enqueue((Math.Round(_clock.Elapsed.TotalMilliseconds, 1), line));
    }

    public void Tick(long n, bool catchUp, byte rosterVersion, IEnumerable<Entry> entries) =>
        Write(new { k = "tick", n, cu = catchUp ? 1 : 0, rv = rosterVersion, e = entries.ToArray() });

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
                    var json = JsonSerializer.Serialize(item.Line, Json);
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
