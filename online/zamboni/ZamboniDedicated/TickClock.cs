using System.Diagnostics;
using System.Runtime.InteropServices;

namespace ZamboniDedicated;

// The relay's tick clock: ticks due exactly one period apart on the Stopwatch. It sleeps until
// about SpinMs before a tick is due, then spins the rest. A tick that starts half a period or
// more late (the relay itself stalled: a GC pause, a busy host) re-anchors the schedule at now,
// so the ticks it missed are never run back to back. A smaller delay keeps the grid: the next
// tick is on time again, so ordinary jitter doesn't slow the 30 Hz rate. One per thread.
public sealed class TickClock : IDisposable
{
    // The high-resolution timer wakes within about 0.5 ms, so a shorter spin tail is enough and
    // saves the CPU 50 above-normal threads would burn.
    private const double SpinMs = 1.0;
    private const double SpinMsHighRes = 0.3;

    private readonly double _period;
    private readonly long _spin;
    private readonly long _stall;
    // Due times count whole periods from an anchor: adding a period rounded to timestamp units
    // to the last due time would drift (33 ns a tick on a 10 MHz Stopwatch).
    private long _anchor = Stopwatch.GetTimestamp();
    private long _ticksSinceAnchor;
    private long _due;
    // Windows: Sleep(1) waits a whole 15.6 ms timer interrupt there, a high-resolution waitable
    // timer about 0.5 ms. Linux sleeps to well under a millisecond with Thread.Sleep.
    private readonly IntPtr _timer;

    public TickClock(double periodMs)
    {
        _period = periodMs * Stopwatch.Frequency / 1000.0;
        _due = _anchor;
        _stall = (long)(_period / 2);
        if (OperatingSystem.IsWindows())
            _timer = CreateWaitableTimerExW(IntPtr.Zero, null, CreateWaitableTimerHighResolution, TimerAllAccess);
        _spin = ToTimestamp(_timer != IntPtr.Zero ? SpinMsHighRes : SpinMs);
    }

    // Waits for the next tick. Returns how many ms late it started when that re-anchored the
    // schedule, else 0.
    public double WaitNext()
    {
        var spinFrom = _due - _spin;
        long now;
        while ((now = Stopwatch.GetTimestamp()) < spinFrom) Sleep(spinFrom - now);
        while ((now = Stopwatch.GetTimestamp()) < _due) Thread.SpinWait(10);
        return Advance(now);
    }

    // Moves the schedule on from a tick that started at now (a Stopwatch timestamp).
    internal double Advance(long now)
    {
        double lateMs = 0;
        if (now - _due >= _stall)
        {
            lateMs = (now - _due) * 1000.0 / Stopwatch.Frequency;
            _anchor = now;
            _ticksSinceAnchor = 0;
        }
        _due = _anchor + (long)(++_ticksSinceAnchor * _period);
        return lateMs;
    }

    private void Sleep(long timestamp)
    {
        if (_timer != IntPtr.Zero)
        {
            // Negative: relative, in 100 ns units.
            long dueTime = -(long)(timestamp * 10_000_000.0 / Stopwatch.Frequency);
            if (SetWaitableTimer(_timer, ref dueTime, 0, IntPtr.Zero, IntPtr.Zero, false))
            {
                WaitForSingleObject(_timer, Infinite);
                return;
            }
        }
        // Sleep takes whole ms: rounding keeps the overshoot within the spin tail.
        var ms = (int)Math.Round(timestamp * 1000.0 / Stopwatch.Frequency);
        if (ms > 0) Thread.Sleep(ms);
        else Thread.SpinWait(10);
    }

    private static long ToTimestamp(double ms) => (long)(ms * Stopwatch.Frequency / 1000.0);

    public void Dispose()
    {
        if (_timer != IntPtr.Zero) CloseHandle(_timer);
    }

    private const uint CreateWaitableTimerHighResolution = 0x2;
    private const uint TimerAllAccess = 0x1F0003;
    private const uint Infinite = 0xFFFFFFFF;

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr CreateWaitableTimerExW(IntPtr attributes, string? name, uint flags, uint access);

    [DllImport("kernel32.dll")]
    private static extern bool SetWaitableTimer(IntPtr timer, ref long dueTime, int period, IntPtr completion, IntPtr arg, bool resume);

    [DllImport("kernel32.dll")]
    private static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);

    [DllImport("kernel32.dll")]
    private static extern bool CloseHandle(IntPtr handle);
}
