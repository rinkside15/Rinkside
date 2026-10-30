using System.Net;
using NLog;

namespace ZamboniDedicated;

// Test-only network trouble for one player, both directions, set with
// NHL_DEDICATED_LAG="<ip>[:port],<delay ms>,<jitter ms>[,<loss 0..1>[,<start s>[,<length s>[,<every s>]]]]".
// The trouble starts <start s> after that player's first packet and lasts <length s>
// (0 = until the end), and with <every s> comes back every <every s> (a flaky line).
// Unset in production: every call is a no-op.
public sealed class LagSim
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public static readonly LagSim? Instance = Parse(Environment.GetEnvironmentVariable("NHL_DEDICATED_LAG"));

    private readonly IPAddress _ip;
    private readonly int _port;
    private readonly int _delayMs;
    private readonly int _jitterMs;
    private readonly double _loss;
    private readonly double _startS;
    private readonly double _lengthS;
    private readonly double _everyS;
    private readonly Random _random = new();
    private DateTime _firstSeen = DateTime.MinValue;

    private LagSim(IPAddress ip, int port, int delayMs, int jitterMs, double loss, double startS, double lengthS, double everyS)
    {
        _ip = ip;
        _port = port;
        _delayMs = delayMs;
        _jitterMs = jitterMs;
        _loss = loss;
        _startS = startS;
        _lengthS = lengthS;
        _everyS = everyS;
    }

    private static LagSim? Parse(string? spec)
    {
        if (string.IsNullOrWhiteSpace(spec)) return null;
        try
        {
            var parts = spec.Split(',');
            var host = parts[0].Split(':');
            var sim = new LagSim(IPAddress.Parse(host[0]), host.Length > 1 ? int.Parse(host[1]) : 0,
                int.Parse(parts[1]), int.Parse(parts[2]),
                parts.Length > 3 ? double.Parse(parts[3], System.Globalization.CultureInfo.InvariantCulture) : 0,
                parts.Length > 4 ? double.Parse(parts[4], System.Globalization.CultureInfo.InvariantCulture) : 0,
                parts.Length > 5 ? double.Parse(parts[5], System.Globalization.CultureInfo.InvariantCulture) : 0,
                parts.Length > 6 ? double.Parse(parts[6], System.Globalization.CultureInfo.InvariantCulture) : 0);
            Logger.Warn($"LAGSIM on: {spec}");
            return sim;
        }
        catch (Exception ex)
        {
            Logger.Warn($"LAGSIM spec '{spec}' not understood: {ex.Message}");
            return null;
        }
    }

    private bool Active(IPEndPoint endpoint)
    {
        if (!endpoint.Address.Equals(_ip) || (_port != 0 && endpoint.Port != _port)) return false;
        var now = DateTime.UtcNow;
        lock (_random)
        {
            if (_firstSeen == DateTime.MinValue) _firstSeen = now;
        }
        double t = (now - _firstSeen).TotalSeconds - _startS;
        if (t < 0) return false;
        if (_everyS > 0) t %= _everyS;
        return _lengthS <= 0 || t < _lengthS;
    }

    private readonly System.Collections.Concurrent.BlockingCollection<(DateTime Due, Action Deliver)> _inQueue = new();
    private readonly System.Collections.Concurrent.BlockingCollection<(DateTime Due, Action Deliver)> _outQueue = new();
    private DateTime _lastDueIn = DateTime.MinValue;
    private DateTime _lastDueOut = DateTime.MinValue;
    private bool _workersStarted;

    // Runs deliver now, later, or never. Jitter is queue-like: a packet never overtakes
    // the one before it in the same direction (real links rarely reorder).
    public void Pass(IPEndPoint endpoint, bool incoming, Action deliver)
    {
        if (!Active(endpoint))
        {
            deliver();
            return;
        }

        lock (_random)
        {
            if (_random.NextDouble() < _loss) return;
            if (!_workersStarted)
            {
                _workersStarted = true;
                StartWorker(_inQueue);
                StartWorker(_outQueue);
            }
            var due = DateTime.UtcNow.AddMilliseconds(_delayMs + (_jitterMs > 0 ? _random.Next(_jitterMs + 1) : 0));
            if (incoming)
            {
                if (due < _lastDueIn) due = _lastDueIn;
                _lastDueIn = due;
                _inQueue.Add((due, deliver));
            }
            else
            {
                if (due < _lastDueOut) due = _lastDueOut;
                _lastDueOut = due;
                _outQueue.Add((due, deliver));
            }
        }
    }

    private static void StartWorker(System.Collections.Concurrent.BlockingCollection<(DateTime Due, Action Deliver)> queue)
    {
        new Thread(() =>
        {
            foreach (var (due, deliver) in queue.GetConsumingEnumerable())
            {
                // (Windows sleeps in ~15 ms steps: only sleep for what's worth it, or the
                // queue falls behind at a few dozen packets a second.)
                var wait = due - DateTime.UtcNow;
                if (wait > TimeSpan.FromMilliseconds(3)) Thread.Sleep(wait);
                try { deliver(); }
                catch (Exception ex) { Logger.Debug(ex, "LAGSIM delivery failed"); }
            }
        }) { IsBackground = true, Name = "LagSim" }.Start();
    }
}
