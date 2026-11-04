using System;
using System.Diagnostics;
using ZamboniDedicated;

internal static class TickClockTests
{
    private const double PeriodMs = 1000.0 / 30;

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    private static long Ts(double ms) => (long)(ms * Stopwatch.Frequency / 1000.0);
    private static double Ms(long from, long to) => (to - from) * 1000.0 / Stopwatch.Frequency;

    public static int Main(string[] args)
    {
        if (args.Length > 0 && args[0] == "bench") return TickClockBench.Run(args);

        // The schedule, on made-up timestamps (independent of how busy this machine is).
        using (var clock = new TickClock(PeriodMs))
        {
            long t0 = Stopwatch.GetTimestamp() + Ts(1000);
            clock.Advance(t0); // the schedule starts at t0
            // On time: 30 ticks a second, no drift.
            for (int i = 1; i < 300; i++) Check(clock.Advance(t0 + Ts(i * PeriodMs)) == 0, $"tick {i} on time re-anchored");
            // 1 ms late keeps the phase: the next tick is still due on the 30 Hz grid.
            long grid = t0 + Ts(300 * PeriodMs);
            Check(clock.Advance(grid + Ts(1)) == 0, "1 ms late re-anchored");
            Check(clock.Advance(grid + Ts(PeriodMs)) == 0, "the tick after a 1 ms late one was off the grid");
            // A 100 ms stall: reported, and the schedule restarts from it instead of running the
            // three missed ticks back to back.
            long stalled = grid + Ts(2 * PeriodMs + 100);
            var late = clock.Advance(stalled);
            Check(Math.Abs(late - 100) < 0.01, $"a 100 ms stall reported {late:F2} ms");
            // Due one period after the stall: 2.5 ms past that is 2.5 ms late.
            late = clock.Advance(stalled + Ts(PeriodMs + 2.5));
            Check(Math.Abs(late - 2.5) < 0.01, $"the tick after a stall was {late:F2} ms late, not 2.5");
        }

        // The real clock waits (90 ticks take 3 s) and only its short tail spins. Loose bounds:
        // a busy machine delays ticks, which the schedule test above covers.
        using (var clock = new TickClock(PeriodMs))
        {
            for (int i = 0; i < 5; i++) clock.WaitNext(); // JIT warm-up
            var cpuStart = Process.GetCurrentProcess().TotalProcessorTime;
            var wallStart = Stopwatch.GetTimestamp();
            for (int i = 0; i < 90; i++) clock.WaitNext();
            var wall = Ms(wallStart, Stopwatch.GetTimestamp());
            var cpu = (Process.GetCurrentProcess().TotalProcessorTime - cpuStart).TotalMilliseconds;
            Check(wall > 2950, $"90 ticks took {wall:F0} ms");
            Check(cpu < wall * 0.15, $"the clock used {cpu:F0} ms of CPU in {wall:F0} ms");
        }

        Console.WriteLine("Tick clock tests passed");
        return 0;
    }
}
