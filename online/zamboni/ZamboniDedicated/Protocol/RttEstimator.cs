namespace ZamboniDedicated.Protocol;

// A connection's smoothed round trip (RFC 6298's 1/8 gain) and the resend timer it sets.
public sealed class RttEstimator
{
    // About two relay ticks at 30 Hz: their ack rides on their next packet, and a resend
    // goes out on our next tick.
    private const int MarginMs = 67;
    private const int MinTimeoutMs = 100;

    public int? SmoothedMs { get; private set; }

    public void Add(int sampleMs) => SmoothedMs = SmoothedMs is int s ? s + (sampleMs - s) / 8 : sampleMs;

    // fallbackMs until the first sample.
    public int TimeoutMs(int fallbackMs) => SmoothedMs is int s ? Math.Max(MinTimeoutMs, s + MarginMs) : fallbackMs;
}
