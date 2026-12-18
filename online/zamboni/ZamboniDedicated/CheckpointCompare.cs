using System.Buffers.Binary;
using System.Text;
using NLog;

namespace ZamboniDedicated;

// Every player's copy sends the relay its checkpoint of each faceoff (online/client/diagnostics/c1_capture.cpp,
// "RSC1" version 2): what that copy is about to load at the faceoff restore. The observer stream
// keeps the first for spectators; this compares them all, so a lobby that splits at a faceoff
// shows which part of the copies' state already differed there and on whose copy.
//
// Why (prod 2026-11-11, game 2901): two of ten copies were out of step at the first sync record
// after the opening faceoff, one skater 0.22 m to the side with the same speed (the 2026-11-07
// game 2228 pattern, still 9 of 124 Team Play games after camgate and the per-tick RNG reseed).
// The sync records start after the faceoff, so they cannot say whether the copies loaded
// different checkpoints or parted after loading the same one; this can.
//
// One line per faceoff: "C1 record X: N copies agree" or, when they differ, each differing part
// with its groups (largest first) and where the bytes part.
public sealed class CheckpointCompare
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    // All copies send right after the same tick; a copy that never sends (an older game, a
    // failed connection) must not hold the comparison forever.
    private const int WaitMs = 5000;

    private readonly Dictionary<uint, (long FirstMs, List<(string Who, List<(string Name, byte[] Bytes)> Parts)> Copies)> _byX = new();

    // Parses a checkpoint into its named parts; null when it is not version 2.
    public static List<(string Name, byte[] Bytes)>? Parts(byte[] c, out uint x) => Parts(c, out x, out _);

    // `end`: where the controllers end (what follows is the client's trailer, its height scales).
    public static List<(string Name, byte[] Bytes)>? Parts(byte[] c, out uint x, out int end)
    {
        x = 0;
        end = 0;
        try
        {
            int at = 4;
            uint U32() { uint v = BinaryPrimitives.ReadUInt32LittleEndian(c.AsSpan(at)); at += 4; return v; }
            byte[] Take(int n) { var b = c.AsSpan(at, n).ToArray(); at += n; return b; }
            if (c.Length < 8 || !c.AsSpan(0, 4).SequenceEqual("RSC1"u8) || U32() != 2) return null;
            x = U32();
            var parts = new List<(string, byte[])>();
            foreach (var name in new[] { "R", "take tick", "ordinal", "seq", "skip counter" })
                parts.Add((name, Take(4)));
            parts.Add(("staged inputs", Take(96)));
            int used = (int)U32();
            if (used < 0 || used > c.Length - at) return null;
            parts.Add(("archive", Take(used)));
            parts.Add(("sitcom", Take(0x48)));
            parts.Add(("line", Take(2)));
            parts.Add(("fight", Take(16)));
            parts.Add(("sync counter", Take(2)));
            uint n = U32();
            for (uint i = 0; i < n && i < 64; i++)
            {
                var code = Take(4);
                var bytes = Take(0x4C);
                parts.Add(($"controller {i}", code.Concat(bytes).ToArray()));
            }
            end = at;
            return parts;
        }
        catch (ArgumentOutOfRangeException)
        {
            return null;
        }
    }

    public void Add(string who, byte[] checkpoint, long nowMs)
    {
        var parts = Parts(checkpoint, out uint x);
        if (parts is null) return;
        if (!_byX.TryGetValue(x, out var entry)) _byX[x] = entry = (nowMs, new());
        entry.Copies.Add((who, parts));
    }

    // Judges each faceoff once every player's copy sent its checkpoint, or WaitMs after the first;
    // returns the log lines (also logged).
    public List<string> Judge(int players, long nowMs)
    {
        var lines = new List<string>();
        foreach (var (x, (firstMs, copies)) in _byX.OrderBy(e => e.Key).ToList())
        {
            if (copies.Count < players && nowMs - firstMs < WaitMs) continue;
            _byX.Remove(x);
            if (copies.Count < 2) continue;
            var line = Describe(x, copies);
            lines.Add(line);
            if (line.Contains(" differ")) Logger.Warn(line); else Logger.Info(line);
        }
        return lines;
    }

    private static string Describe(uint x, List<(string Who, List<(string Name, byte[] Bytes)> Parts)> copies)
    {
        var names = copies.SelectMany(c => c.Parts.Select(p => p.Name)).Distinct().ToList();
        var differing = new List<string>();
        foreach (var name in names)
        {
            var groups = copies
                .GroupBy(c => Convert.ToHexString(c.Parts.FirstOrDefault(p => p.Name == name).Bytes ?? Array.Empty<byte>()))
                .OrderByDescending(g => g.Count())
                .ToList();
            if (groups.Count < 2) continue;
            var majority = Convert.FromHexString(groups[0].Key);
            var text = new StringBuilder($"{name} ");
            for (int i = 0; i < groups.Count; i++)
            {
                var bytes = Convert.FromHexString(groups[i].Key);
                text.Append(i == 0 ? "(" : " | ");
                text.Append(string.Join(",", groups[i].Select(c => c.Who)));
                if (bytes.Length <= 8) text.Append($": {groups[i].Key}");
                else if (i > 0) text.Append($": {Where(majority, bytes)}");
            }
            differing.Add(text.Append(')').ToString());
        }
        return differing.Count == 0
            ? $"C1 record {x}: {copies.Count} copies agree"
            : $"C1 record {x}: {copies.Count} copies differ in {string.Join("; ", differing)}";
    }

    // Where `bytes` parts from `majority`: the number of differing bytes and the first few offsets.
    private static string Where(byte[] majority, byte[] bytes)
    {
        if (majority.Length != bytes.Length) return $"{bytes.Length} bytes vs {majority.Length}";
        var at = Enumerable.Range(0, bytes.Length).Where(i => bytes[i] != majority[i]).ToList();
        var first = string.Join(" ", at.Take(8).Select(i => $"+{i:X}:{majority[i]:X2}>{bytes[i]:X2}"));
        return $"{at.Count} bytes differ, {first}{(at.Count > 8 ? " ..." : "")}";
    }
}
