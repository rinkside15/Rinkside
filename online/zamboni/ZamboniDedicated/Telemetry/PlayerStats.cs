namespace ZamboniDedicated.Telemetry;

// One player's connection over one telemetry interval (the contract's kind "player").
// Fed from the relay's tick thread only.
public sealed class PlayerStats
{
    // A gap in their packets this long counts as a silence (Dedicated.HiccupLogMs).
    public const double SilenceMs = 300;

    // Samples kept per interval: a flood of packets can't grow the lists the tick thread sorts.
    private const int MaxSamples = 2000;

    private readonly List<double> _rtts = new();
    private double _jitterSum;
    private double _lastArrivalMs = -1;
    private double _gapMaxMs;
    private int _silences;
    private readonly List<double> _offsets = new();
    private int _backlogMax;
    private int _emptyTicks, _folds, _resendRequests, _retransmits, _catchUpTicks, _endpointChanges;

    // A round trip from a sync echo; out-of-range values (no echo of ours yet) are ignored.
    public void Rtt(double ms)
    {
        if (ms is < 0 or > 10000 || _rtts.Count >= MaxSamples) return;
        if (_rtts.Count > 0) _jitterSum += Math.Abs(ms - _rtts[^1]);
        _rtts.Add(ms);
    }

    // Any packet from them, at the time it arrived.
    public void Arrival(double ms)
    {
        if (_lastArrivalMs >= 0)
        {
            double gap = ms - _lastArrivalMs;
            _gapMaxMs = Math.Max(_gapMaxMs, gap);
            if (gap >= SilenceMs) _silences++;
        }
        _lastArrivalMs = ms;
    }

    // A new input: when it arrived against the deadline of the tick that first could send it
    // (negative: before it), and how many of theirs were then queued.
    public void Input(double offsetMs, int backlog)
    {
        if (_offsets.Count < MaxSamples) _offsets.Add(offsetMs);
        _backlogMax = Math.Max(_backlogMax, backlog);
    }

    public void Counters(int emptyTicks, int folds, int resendRequests, int retransmits)
    {
        _emptyTicks += emptyTicks;
        _folds += folds;
        _resendRequests += resendRequests;
        _retransmits += retransmits;
    }

    public void CatchUp() => _catchUpTicks++;
    public void EndpointChange() => _endpointChanges++;

    // The interval's fields, and a fresh start for the next one.
    public Dictionary<string, object?> Take(double intervalS)
    {
        var fields = new Dictionary<string, object?>
        {
            ["interval_s"] = Math.Round(intervalS, 1),
            ["rtt_ms"] = _rtts.Count > 0 ? Math.Round(Percentile(_rtts, 50), 1) : null,
            ["jitter_ms"] = _rtts.Count > 1 ? Math.Round(_jitterSum / (_rtts.Count - 1), 1) : null,
            ["uplink_gap_max_ms"] = _lastArrivalMs >= 0 ? Math.Round(_gapMaxMs, 1) : null,
            ["resend_requests"] = _resendRequests,
            ["retransmits"] = _retransmits,
            ["arrival_offset_ms_p50"] = _offsets.Count > 0 ? Math.Round(Percentile(_offsets, 50), 1) : null,
            ["arrival_offset_ms_p95"] = _offsets.Count > 0 ? Math.Round(Percentile(_offsets, 95), 1) : null,
            ["backlog_max"] = _backlogMax,
            ["folds"] = _folds,
            ["empty_ticks"] = _emptyTicks,
            ["catchup_ticks_caused"] = _catchUpTicks,
            ["silences"] = _silences,
            ["endpoint_changes"] = _endpointChanges,
        };
        _rtts.Clear();
        _jitterSum = _gapMaxMs = 0;
        _offsets.Clear();
        _silences = _backlogMax = _emptyTicks = _folds = _resendRequests = _retransmits = _catchUpTicks = _endpointChanges = 0;
        // _lastArrivalMs stays: a gap across two intervals still counts.
        return fields;
    }

    // Nearest rank. Sorts the list.
    public static double Percentile(List<double> values, double p)
    {
        values.Sort();
        int rank = (int)Math.Ceiling(p / 100 * values.Count);
        return values[Math.Clamp(rank - 1, 0, values.Count - 1)];
    }
}
