using System.Collections.Concurrent;
using System.Net;
using NLog;

namespace ZamboniDedicated;

// Test-only network trouble, per player, set with NHL_DEDICATED_LAG="<profile>[;<profile>...]".
// A profile is "<ip>[:port]" then comma-separated settings, positional (the original form)
//   <delay ms>,<jitter ms>[,<loss 0..1>[,<start s>[,<length s>[,<every s>]]]]
// and/or by name, in any order:
//   delay=<ms> jitter=<ms> loss=<0..1> start=<s> length=<s> every=<s>
//   burst=<chance 0..1>:<mean packets>  hitch=<every s>:<ms>  seed=<int>  dir=up|down|both
// The trouble starts <start s> after that profile's first packet and lasts <length s>
// (0 = until the end), and with <every s> comes back every <every s> (a flaky line). up =
// packets to the relay, down = packets from it. With a seed the same packets are dropped and
// held on every run. A packet takes the first profile that matches its address, port and
// direction; e.g. "127.0.0.1:40000,dir=down,loss=0.02,seed=1;127.0.0.1:40001,delay=80,jitter=20".
// Unset in production: every call is a no-op.
public sealed class LagSim
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public static readonly LagSim? Instance = Parse(Environment.GetEnvironmentVariable("NHL_DEDICATED_LAG"));

    private readonly List<Link> _links;

    private LagSim(List<Link> links) => _links = links;

    private static LagSim? Parse(string? spec)
    {
        if (string.IsNullOrWhiteSpace(spec)) return null;
        try
        {
            var sim = new LagSim(LagProfile.ParseAll(spec).Select(p => new Link(p)).ToList());
            Logger.Warn($"LAGSIM on: {spec}");
            return sim;
        }
        catch (Exception ex)
        {
            Logger.Warn($"LAGSIM spec '{spec}' not understood: {ex.Message}");
            return null;
        }
    }

    // Runs deliver now, later, or never.
    public void Pass(IPEndPoint endpoint, bool incoming, Action deliver)
    {
        var link = _links.FirstOrDefault(l => l.Profile.Matches(endpoint, incoming));
        if (link is null) deliver();
        else link.Pass(incoming, deliver);
    }

    private sealed class Link(LagProfile profile)
    {
        public LagProfile Profile { get; } = profile;
        private readonly BlockingCollection<(DateTime Due, Action Deliver)> _inQueue = new();
        private readonly BlockingCollection<(DateTime Due, Action Deliver)> _outQueue = new();
        private DateTime _firstSeen = DateTime.MinValue;
        private DateTime _lastDueIn = DateTime.MinValue;
        private DateTime _lastDueOut = DateTime.MinValue;
        private bool _workersStarted;

        // Jitter is queue-like: a packet never overtakes the one before it in the same
        // direction (real links rarely reorder).
        public void Pass(bool incoming, Action deliver)
        {
            var now = DateTime.UtcNow;
            lock (this)
            {
                if (_firstSeen == DateTime.MinValue) _firstSeen = now;
                double t = (now - _firstSeen).TotalSeconds;
                if (Profile.Active(t))
                {
                    if (Profile.Next(incoming, t) is not { } holdMs) return;
                    if (!_workersStarted)
                    {
                        _workersStarted = true;
                        StartWorker(_inQueue);
                        StartWorker(_outQueue);
                    }
                    var due = now.AddMilliseconds(holdMs);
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
                    return;
                }
            }
            deliver(); // outside the lock: a socket send must not serialise the relay's threads
        }
    }

    private static void StartWorker(BlockingCollection<(DateTime Due, Action Deliver)> queue)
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
