using System;
using System.Linq;
using ZamboniDedicated;

internal static class LagProfileTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    // Drop pattern of n packets one way, as a string of 'x' (dropped) and '.'.
    private static string Pattern(LagProfile p, bool incoming, int n) =>
        new string(Enumerable.Range(0, n).Select(_ => p.Next(incoming, 1) is null ? 'x' : '.').ToArray());

    public static void Main()
    {
        // A seed repeats the same drops, and the two directions do not share a pattern.
        string a = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), false, 200);
        string b = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), false, 200);
        string c = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), true, 200);
        Check(a == b, "same seed, same drops");
        Check(a != c, "uplink and downlink draw separately");

        // Loss rate.
        int n = 200000;
        int lost = Pattern(LagProfile.Parse("192.0.2.1,loss=0.02,seed=1"), false, n).Count(ch => ch == 'x');
        Check(Math.Abs(lost / (double)n - 0.02) < 0.002, $"2% loss gave {lost / (double)n:P2}");

        // Bursts: about chance x length of packets lost, in runs averaging length.
        string bursts = Pattern(LagProfile.Parse("192.0.2.1,burst=0.01:5,seed=3"), false, n);
        var runs = bursts.Split('.', StringSplitOptions.RemoveEmptyEntries);
        double meanRun = runs.Average(r => r.Length);
        Check(Math.Abs(meanRun - 5) < 0.5, $"mean burst {meanRun:F2} packets, wanted 5");
        double burstLoss = bursts.Count(ch => ch == 'x') / (double)n;
        Check(burstLoss > 0.035 && burstLoss < 0.06, $"burst loss {burstLoss:P2}");

        // Delay and jitter stay in range; a hitch holds a packet to its end, plus the delay.
        var jittery = LagProfile.Parse("192.0.2.1,delay=50,jitter=20,seed=5");
        var holds = Enumerable.Range(0, 1000).Select(_ => jittery.Next(true, 1)!.Value).ToList();
        Check(holds.Min() >= 50 && holds.Max() <= 70 && holds.Max() > holds.Min(), "delay + jitter range");
        var hitchy = LagProfile.Parse("192.0.2.1,delay=10,hitch=10:500");
        Check(Math.Abs(hitchy.Next(false, 20.1)!.Value - 410) < 1e-6, "100 ms into a 500 ms hitch: held 400 + 10");
        Check(hitchy.Next(false, 20.6) == 10, "after the hitch: just the delay");

        Console.WriteLine("lag profile tests passed");
    }
}
