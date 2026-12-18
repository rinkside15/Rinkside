namespace ZamboniGameServerProvider;

// The relay ports one provider hands out, [start, end). Take reports when use first reaches
// AlertPercent; it reports again only after use has dropped below it.
public sealed class PortPool
{
    public const int AlertPercent = 80;
    private readonly Queue<ushort> _free = new();
    private bool _alerted;

    public int Capacity { get; }
    public int InUse => Capacity - _free.Count;

    public PortPool(ushort start, ushort end)
    {
        for (ushort p = start; p < end; p++) _free.Enqueue(p);
        Capacity = _free.Count;
    }

    private bool AtAlert => InUse * 100 >= Capacity * AlertPercent;

    public bool TryTake(out ushort port, out bool alert)
    {
        lock (_free)
        {
            alert = false;
            if (!_free.TryDequeue(out port)) return false;
            if (AtAlert && !_alerted) _alerted = alert = true;
            return true;
        }
    }

    public void Return(ushort port)
    {
        lock (_free)
        {
            _free.Enqueue(port);
            if (!AtAlert) _alerted = false;
        }
    }
}
