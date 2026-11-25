namespace ZamboniDedicated.Protocol;

// Loading into the match: no copy starts until every player's game said it loaded, so one game
// that never finishes loading held the whole lobby on the loading screen until everyone quit (live,
// 2026-11-25: one player's game in 5 lobbies of 8-12). In 115 lobbies that started, the last game
// loaded at most 5.5 s after the first; the players still loading LimitMs after the first are dropped.
public sealed class LoadDeadline
{
    public const int LimitMs = 60000;

    private long _firstReadyMs = -1;

    public void Ready(long nowMs)
    {
        if (_firstReadyMs < 0) _firstReadyMs = nowMs;
    }

    public bool Expired(long nowMs) => _firstReadyMs >= 0 && nowMs - _firstReadyMs >= LimitMs;
}
