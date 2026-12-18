namespace ZamboniDedicated.Telemetry;

// One relay instance's telemetry: a "player" line per player and a "ticks" line every
// IntervalMs, events as they happen. Slots only: never an address, port or name.
// Used from the relay's tick thread only.
public sealed class RelayTelemetry
{
    public const int IntervalMs = 10000;

    private readonly ulong _game;
    private readonly double _tickPeriodMs;
    private readonly Action<string> _post;
    private readonly Dictionary<byte, PlayerStats> _players = new();
    private readonly List<double> _tickIntervals = new();
    private double _lastTickMs = -1;
    private double _intervalStartMs = -1;
    private int _backToBack;

    public RelayTelemetry(ulong game, double tickPeriodMs, Action<string> post)
    {
        _game = game;
        _tickPeriodMs = tickPeriodMs;
        _post = post;
    }

    public PlayerStats Player(byte slot)
    {
        if (!_players.TryGetValue(slot, out var stats)) _players[slot] = stats = new PlayerStats();
        return stats;
    }

    // Every run of the tick loop, at the time it ran.
    public void Tick(double nowMs)
    {
        if (_intervalStartMs < 0) _intervalStartMs = nowMs;
        if (_lastTickMs >= 0)
        {
            double interval = nowMs - _lastTickMs;
            _tickIntervals.Add(interval);
            // A late tick run right after the one before instead of on its own deadline.
            if (interval < _tickPeriodMs / 2) _backToBack++;
        }
        _lastTickMs = nowMs;
        if (nowMs - _intervalStartMs >= IntervalMs) Flush(nowMs);
    }

    public void Event(string evt, int? slot = null, string? reason = null, object? detail = null) =>
        _post(Line("event", new Dictionary<string, object?> { ["event"] = evt, ["slot"] = slot, ["reason"] = reason, ["detail"] = detail }));

    // A player left: their part interval goes out now.
    public void Left(byte slot, double nowMs, string? reason)
    {
        if (_players.Remove(slot, out var stats)) _post(PlayerLine(slot, stats, nowMs));
        Event("leave", slot, reason);
    }

    public void End(double nowMs)
    {
        Flush(nowMs);
        Event("end");
    }

    private void Flush(double nowMs)
    {
        if (_intervalStartMs < 0) return;
        foreach (var (slot, stats) in _players) _post(PlayerLine(slot, stats, nowMs));
        if (_tickIntervals.Count > 0)
        {
            _post(Line("ticks", new Dictionary<string, object?>
            {
                ["interval_s"] = Math.Round((nowMs - _intervalStartMs) / 1000, 1),
                ["ticks"] = _tickIntervals.Count,
                ["interval_ms_p50"] = Math.Round(PlayerStats.Percentile(_tickIntervals, 50), 2),
                ["interval_ms_p99"] = Math.Round(PlayerStats.Percentile(_tickIntervals, 99), 2),
                ["interval_ms_max"] = Math.Round(_tickIntervals.Max(), 2),
                ["back_to_back"] = _backToBack,
            }));
        }
        _tickIntervals.Clear();
        _backToBack = 0;
        _intervalStartMs = nowMs;
    }

    private string PlayerLine(byte slot, PlayerStats stats, double nowMs)
    {
        var fields = stats.Take((nowMs - _intervalStartMs) / 1000);
        fields["slot"] = slot;
        return Line("player", fields);
    }

    private string Line(string kind, Dictionary<string, object?> fields) => TelemetrySink.Line("relay", _game, kind, fields);
}
