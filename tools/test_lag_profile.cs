using System;
using System.Linq;
using System.Net;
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
        // The original positional form still means what it did.
        var legacy = LagProfile.Parse("192.0.2.1:3659,80,20,0.01,5,2,30");
        Check(legacy.Ip.Equals(IPAddress.Parse("192.0.2.1")) && legacy.Port == 3659, "legacy endpoint");
        Check(legacy.DelayMs == 80 && legacy.JitterMs == 20 && legacy.Loss == 0.01, "legacy delay/jitter/loss");
        Check(legacy.StartS == 5 && legacy.LengthS == 2 && legacy.EveryS == 30, "legacy start/length/every");
        Check(legacy.Incoming is null && legacy.Seed is null, "legacy is both ways, unseeded");
        Check(!legacy.Active(4.9) && legacy.Active(5.1) && !legacy.Active(7.1) && legacy.Active(35.5), "legacy window");
        Check(LagProfile.Parse("192.0.2.1,0,0").Port == 0, "no port = any port");

        // Several profiles, named settings, direction.
        var all = LagProfile.ParseAll("192.0.2.1:40000,dir=down,loss=0.02,seed=7; 192.0.2.1:40001,40,10,hitch=10:500,burst=0.01:4");
        Check(all.Count == 2, "two profiles");
        var down = all[0];
        var from40000 = new IPEndPoint(IPAddress.Parse("192.0.2.1"), 40000);
        Check(down.Matches(from40000, false) && !down.Matches(from40000, true), "dir=down matches only packets from the relay");
        Check(!down.Matches(new IPEndPoint(IPAddress.Parse("192.0.2.1"), 40001), false), "other port");
        Check(all[1].DelayMs == 40 && all[1].JitterMs == 10 && all[1].HitchEveryS == 10 && all[1].HitchMs == 500, "mixed form");
        Check(all[1].BurstChance == 0.01 && all[1].BurstLength == 4, "burst");

        // A seed repeats the same drops, and the two directions do not share a pattern.
        string a = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), false, 200);
        string b = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), false, 200);
        string c = Pattern(LagProfile.Parse("192.0.2.1,loss=0.3,seed=42"), true, 200);
        Check(a == b, "same seed, same drops");
        Check(a != c, "uplink and downlink draw separately");

        // Positional values count among themselves, whatever named ones sit before them.
        var mixedOrder = LagProfile.Parse("192.0.2.1:40000,dir=down,80,20");
        Check(mixedOrder.DelayMs == 80 && mixedOrder.JitterMs == 20 && mixedOrder.Loss == 0, "positional after named");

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

        foreach (var bad in new[] { "nonsense,1,2", "192.0.2.1,dir=sideways", "192.0.2.1,burst=0.1", "192.0.2.1,colour=red", "192.0.2.1,1,2,0,0,0,0,9", "192.0.2.1,loss=20", "192.0.2.1,burst=2:3" })
        {
            try
            {
                LagProfile.ParseAll(bad);
                throw new Exception($"'{bad}' should not parse");
            }
            catch (FormatException) { }
        }

        Console.WriteLine("lag profile tests passed");
    }
}
