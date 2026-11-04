using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;

namespace ZamboniDedicated.Telemetry;

// Telemetry lines (one JSON object each, the match server's /api/server/telemetry contract)
// waiting for the Blaze server's TelemetryForwarder, which drains them every 10 s. Off until
// the forwarder starts (a relay run on its own has nobody to send them). Never blocks and
// never grows past MaxQueued: lines beyond it are dropped and counted.
public static class TelemetrySink
{
    public const int MaxQueued = 20000;
    public const int MaxBatchBytes = 256 * 1024;

    public static volatile bool Enabled;
    private static readonly ConcurrentQueue<string> Lines = new();
    private static long _dropped;
    public static long Dropped => Interlocked.Read(ref _dropped);
    // Released at a match's end so its last lines go out without waiting for the interval.
    public static readonly SemaphoreSlim Wake = new(0);

    public static void Post(string line)
    {
        if (!Enabled) return;
        if (Lines.Count >= MaxQueued) Interlocked.Increment(ref _dropped);
        else Lines.Enqueue(line);
    }

    public static void WakeSender()
    {
        if (Wake.CurrentCount == 0) Wake.Release();
    }

    // The contract's common fields first; null fields are left out (not measured).
    public static string Line(string src, ulong game, string kind, IEnumerable<KeyValuePair<string, object?>> fields)
    {
        var line = new Dictionary<string, object?>
        {
            ["v"] = 1, ["src"] = src, ["game"] = game, ["ts"] = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(), ["kind"] = kind
        };
        foreach (var (key, value) in fields)
            if (value is not null) line[key] = value;
        return JsonSerializer.Serialize(line);
    }

    public static void Event(string src, ulong game, string evt, int? slot = null, string? reason = null, object? detail = null)
    {
        if (Enabled) Post(Line(src, game, "event", new Dictionary<string, object?> { ["event"] = evt, ["slot"] = slot, ["reason"] = reason, ["detail"] = detail }));
    }

    // Up to MaxBatchBytes of queued lines as one NDJSON body (null: none queued). One reader only.
    public static string? TakeBatch(int maxBytes = MaxBatchBytes)
    {
        var body = new StringBuilder();
        int bytes = 0;
        while (Lines.TryPeek(out var line))
        {
            int size = Encoding.UTF8.GetByteCount(line) + 1;
            if (size > maxBytes)
            {
                Lines.TryDequeue(out _);
                Interlocked.Increment(ref _dropped);
                continue;
            }
            if (bytes + size > maxBytes) break;
            Lines.TryDequeue(out _);
            body.Append(line).Append('\n');
            bytes += size;
        }
        return bytes == 0 ? null : body.ToString();
    }

    // A batch that was taken but couldn't be sent.
    public static void CountDropped(string batch) => Interlocked.Add(ref _dropped, batch.Count(c => c == '\n'));

    // The match server can't be reached: what is queued is dropped rather than kept.
    public static void DropQueued()
    {
        while (Lines.TryDequeue(out _)) Interlocked.Increment(ref _dropped);
    }
}
