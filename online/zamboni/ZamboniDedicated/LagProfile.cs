using System.Globalization;
using System.Net;

namespace ZamboniDedicated;

// One LagSim profile: the trouble one player's link gets (LagSim.cs has the syntax). Kept free
// of NLog and threads so tools/tests/test_lag_profile.ps1 can compile it on its own.
public sealed class LagProfile
{
    public IPAddress Ip { get; private set; } = IPAddress.None;
    public int Port { get; private set; }
    public int DelayMs { get; private set; }
    public int JitterMs { get; private set; }
    public double Loss { get; private set; }
    public double StartS { get; private set; }
    public double LengthS { get; private set; }
    public double EveryS { get; private set; }
    // Burst loss: each packet starts a burst with chance BurstChance; a burst drops packets in
    // a row and ends after each one with chance 1/BurstLength (mean BurstLength packets).
    public double BurstChance { get; private set; }
    public double BurstLength { get; private set; }
    // Hitch: every HitchEveryS the link holds everything for HitchMs, then lets it all through
    // (each packet still gets its delay after that).
    public double HitchEveryS { get; private set; }
    public int HitchMs { get; private set; }
    // null: both directions. true: only packets to the relay (uplink); false: only from it.
    public bool? Incoming { get; private set; }
    public int? Seed { get; private set; }

    private Random _randomIn = new(), _randomOut = new();
    private bool _burstIn, _burstOut;

    private static readonly string[] Positional = ["delay", "jitter", "loss", "start", "length", "every"];

    // "<profile>[;<profile>...]". Throws FormatException on anything it does not understand.
    public static List<LagProfile> ParseAll(string spec) =>
        spec.Split(';', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).Select(Parse).ToList();

    public static LagProfile Parse(string spec)
    {
        var parts = spec.Split(',', StringSplitOptions.TrimEntries);
        var profile = new LagProfile();
        var host = parts[0].Split(':');
        if (!IPAddress.TryParse(host[0], out var ip)) throw new FormatException($"'{host[0]}' is not an IP address");
        profile.Ip = ip;
        profile.Port = host.Length > 1 ? int.Parse(host[1], CultureInfo.InvariantCulture) : 0;
        int pos = 0; // positional values count among themselves, not against named ones
        for (int i = 1; i < parts.Length; i++)
        {
            var kv = parts[i].Split('=', 2);
            string key = kv.Length == 2 ? kv[0].ToLowerInvariant()
                : pos < Positional.Length ? Positional[pos++] : throw new FormatException($"too many values at '{parts[i]}'");
            profile.Set(key, kv[^1]);
        }
        if (profile.Seed is { } seed)
        {
            profile._randomIn = new Random(seed);
            profile._randomOut = new Random(seed + 1);
        }
        return profile;
    }

    private void Set(string key, string value)
    {
        double D(string s) => double.Parse(s, CultureInfo.InvariantCulture);
        int I(string s) => int.Parse(s, CultureInfo.InvariantCulture);
        (string, string) Pair(string s) => s.Split(':') is [var a, var b] ? (a, b) : throw new FormatException($"'{s}' is not <a>:<b>");
        double Chance(double c) => c is >= 0 and <= 1 ? c : throw new FormatException($"chance {c} is outside 0..1");
        switch (key)
        {
            case "delay": DelayMs = I(value); break;
            case "jitter": JitterMs = I(value); break;
            case "loss": Loss = Chance(D(value)); break;
            case "start": StartS = D(value); break;
            case "length": LengthS = D(value); break;
            case "every": EveryS = D(value); break;
            case "seed": Seed = I(value); break;
            case "burst":
                var (chance, length) = Pair(value);
                BurstChance = Chance(D(chance));
                BurstLength = Math.Max(1, D(length));
                break;
            case "hitch":
                var (every, ms) = Pair(value);
                HitchEveryS = D(every);
                HitchMs = I(ms);
                break;
            case "dir":
                Incoming = value switch
                {
                    "both" => null,
                    "up" => true,
                    "down" => false,
                    _ => throw new FormatException($"dir must be up, down or both, not '{value}'")
                };
                break;
            default: throw new FormatException($"unknown key '{key}'");
        }
    }

    public bool Matches(IPEndPoint endpoint, bool incoming) =>
        endpoint.Address.Equals(Ip) && (Port == 0 || endpoint.Port == Port) && (Incoming is null || Incoming == incoming);

    // t: seconds since this profile first saw a packet. False: the trouble is off right now.
    public bool Active(double t)
    {
        t -= StartS;
        if (t < 0) return false;
        if (EveryS > 0) t %= EveryS;
        return LengthS <= 0 || t < LengthS;
    }

    // One packet while Active: null = dropped, else how long to hold it (ms).
    public double? Next(bool incoming, double t)
    {
        var random = incoming ? _randomIn : _randomOut;
        ref bool burst = ref incoming ? ref _burstIn : ref _burstOut;
        if (burst)
        {
            if (random.NextDouble() < 1 / BurstLength) burst = false;
            return null;
        }
        if (BurstChance > 0 && random.NextDouble() < BurstChance)
        {
            burst = BurstLength > 1 && random.NextDouble() >= 1 / BurstLength;
            return null;
        }
        if (Loss > 0 && random.NextDouble() < Loss) return null;

        double hold = DelayMs + (JitterMs > 0 ? random.Next(JitterMs + 1) : 0);
        if (HitchEveryS > 0)
        {
            double intoHitchMs = (t - StartS) % HitchEveryS * 1000;
            if (intoHitchMs < HitchMs) hold += HitchMs - intoHitchMs;
        }
        return hold;
    }
}
