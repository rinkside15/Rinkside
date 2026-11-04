namespace ZamboniDedicated.Protocol;

// Keeps multi-fragment lobby messages whole: the game reassembles them in arrival order with
// no sender field, so two senders' fragments must not interleave. While one sender's message
// is open, other senders' fragments wait here, each sender's in its own order.
// The fragment header layout is unproven (experiment D3), so a fragment is taken as the last of
// its message when it is shorter than a full one (fullSize bytes): a message whose last
// fragment happens to be exactly full, or a wrong fullSize, only holds the others for HoldLimitMs.
public sealed class LobbyFragmentGrouper<T>
{
    public const int HoldLimitMs = 500;
    private readonly int _fullSize;
    private readonly List<(byte Sender, T Item, int Length, long QueuedMs)> _held = new();
    private byte? _open;
    private long _openSinceMs;

    public LobbyFragmentGrouper(int fullSize) => _fullSize = fullSize;

    public int HeldCount => _held.Count;

    // What to forward now, in order: nothing (held) or this fragment and any it released.
    public List<(byte Sender, T Item)> Add(byte sender, T item, int length, long nowMs)
    {
        var ready = new List<(byte, T)>();
        if (_open is { } open && open != sender)
        {
            _held.Add((sender, item, length, nowMs));
            return ready;
        }
        Pass(sender, item, length, nowMs, ready);
        Drain(nowMs, ready);
        return ready;
    }

    // Every tick: an open message that stalled (sender gone, or a misjudged end) stops holding the rest.
    public List<(byte Sender, T Item)> Expire(long nowMs)
    {
        var ready = new List<(byte, T)>();
        // Timed from the oldest held fragment too: a sender whose fragments keep arriving must not hold the rest for good.
        if (_open is null || (nowMs - _openSinceMs < HoldLimitMs && (_held.Count == 0 || nowMs - _held[0].QueuedMs < HoldLimitMs))) return ready;
        _open = null;
        Drain(nowMs, ready);
        return ready;
    }

    private void Pass(byte sender, T item, int length, long nowMs, List<(byte, T)> ready)
    {
        ready.Add((sender, item));
        _open = length >= _fullSize ? sender : null;
        _openSinceMs = nowMs;
    }

    // Release held fragments in arrival order until one opens a message; then only that
    // sender's fragments may pass the others still held.
    private void Drain(long nowMs, List<(byte, T)> ready)
    {
        while (true)
        {
            int i = _open is { } open ? _held.FindIndex(h => h.Sender == open) : _held.Count > 0 ? 0 : -1;
            if (i < 0) return;
            var (sender, item, length, _) = _held[i];
            _held.RemoveAt(i);
            Pass(sender, item, length, nowMs, ready);
        }
    }
}
