using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime;
using System.Threading;
using System.Threading.Tasks;
using ZamboniDedicated;

// Many relay clocks at once beside a Blaze-like allocation load: tick intervals for the old
// Sleep(1) loop and TickClock. Args: bench old|new [clocks] [seconds] [loaders] [lowlatency].
internal static class TickClockBench
{
    private const double PeriodMs = 1000.0 / 30;
    private static volatile bool _stop;

    public static int Run(string[] args)
    {
        bool useNew = args.Length > 1 && args[1] == "new";
        int clocks = args.Length > 2 ? int.Parse(args[2]) : 50;
        int seconds = args.Length > 3 ? int.Parse(args[3]) : 20;
        int loaderCount = args.Length > 4 ? int.Parse(args[4]) : 4;
        if (args.Contains("lowlatency")) GCSettings.LatencyMode = GCLatencyMode.SustainedLowLatency;

        var stamps = new long[clocks][];
        var counts = new int[clocks];
        var threads = new Thread[clocks];
        for (int c = 0; c < clocks; c++)
        {
            int id = c;
            stamps[id] = new long[seconds * 30 + 60];
            threads[id] = new Thread(() =>
            {
                if (useNew) NewClock(stamps[id], ref counts[id]);
                else OldClock(stamps[id], ref counts[id]);
            }) { IsBackground = true, Priority = ThreadPriority.AboveNormal };
        }

        // Blaze stand-in: thread-pool work allocating short- and long-lived objects, so every
        // generation collects. Its throughput shows whether the relays starve it.
        long loadOps = 0;
        var loaders = Enumerable.Range(0, loaderCount).Select(seed => Task.Run(() =>
        {
            var rng = new Random(seed);
            var keep = new object[25_000];
            long ops = 0;
            while (!_stop)
            {
                keep[rng.Next(keep.Length)] = new byte[rng.Next(64, 4096)];
                _ = new List<int>(rng.Next(1, 64));
                ops++;
            }
            Interlocked.Add(ref loadOps, ops);
        })).ToArray();

        var gcBefore = (GC.CollectionCount(0), GC.CollectionCount(1), GC.CollectionCount(2), GC.GetTotalPauseDuration());
        var cpuBefore = Process.GetCurrentProcess().TotalProcessorTime;
        foreach (var t in threads) t.Start();
        Thread.Sleep(seconds * 1000);
        _stop = true;
        foreach (var t in threads) t.Join();
        Task.WaitAll(loaders);
        var cpu = (Process.GetCurrentProcess().TotalProcessorTime - cpuBefore).TotalSeconds;

        var intervals = new List<double>();
        for (int c = 0; c < clocks; c++)
            for (int i = 31; i < counts[c]; i++) // the first second warms up
                intervals.Add((stamps[c][i] - stamps[c][i - 1]) * 1000.0 / Stopwatch.Frequency);
        intervals.Sort();
        double P(double q) => intervals[(int)(q * (intervals.Count - 1))];
        int backToBack = intervals.Count(x => x < PeriodMs / 2);
        int overBudget = intervals.Count(x => x > PeriodMs + 2);
        double rate = intervals.Count / intervals.Sum() * 1000;

        Console.WriteLine($"{(useNew ? "new" : "old")} clocks={clocks} loaders={loaderCount} gc={(GCSettings.IsServerGC ? "server" : "workstation")} " +
                          $"latency={GCSettings.LatencyMode} ticks={intervals.Count} rate={rate:F3}/s " +
                          $"p50={P(0.5):F2} p99={P(0.99):F2} max={intervals[^1]:F2} ms back-to-back={backToBack} over+2ms={overBudget} " +
                          $"gc0/1/2={GC.CollectionCount(0) - gcBefore.Item1}/{GC.CollectionCount(1) - gcBefore.Item2}/{GC.CollectionCount(2) - gcBefore.Item3} " +
                          $"gcpause={(GC.GetTotalPauseDuration() - gcBefore.Item4).TotalMilliseconds:F0}ms cpu={cpu / seconds:F2}cores " +
                          $"load={loadOps / seconds / 1e6:F2}Mops/s");
        return 0;
    }

    private static void OldClock(long[] stamps, ref int count)
    {
        // Dedicated.MainLoop as it was.
        var clock = Stopwatch.StartNew();
        double next = 0;
        while (!_stop && count < stamps.Length)
        {
            if (clock.Elapsed.TotalMilliseconds >= next)
            {
                stamps[count++] = Stopwatch.GetTimestamp();
                Work();
                next += PeriodMs;
            }
            else Thread.Sleep(1);
        }
    }

    private static void NewClock(long[] stamps, ref int count)
    {
        using var clock = new TickClock(PeriodMs);
        while (!_stop && count < stamps.Length)
        {
            clock.WaitNext();
            stamps[count++] = Stopwatch.GetTimestamp();
            Work();
        }
    }

    // A tick's garbage: Dedicated builds a dictionary and a packet per player.
    private static void Work()
    {
        var inputs = new Dictionary<int, byte[]>();
        for (int p = 0; p < 12; p++) inputs[p] = new byte[96];
        GC.KeepAlive(inputs);
    }
}
