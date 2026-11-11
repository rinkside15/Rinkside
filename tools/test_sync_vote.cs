using System;
using System.Collections.Generic;
using System.Linq;
using ZamboniDedicated;

// SyncVote (tools/zamboni/ZamboniDedicated/SyncVote.cs): who is out of step, and when a player
// out of step is dropped; CheckpointCompare: which copies' faceoff checkpoints differ. NLog and
// the packet class are stubbed below.
internal static class SyncVoteTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    // A version 2 checkpoint (src/online/c1_capture.cpp Serialize) with a 32-byte archive.
    private static byte[] Checkpoint(uint x, uint skip, byte archiveByte)
    {
        var o = new List<byte>("RSC1"u8.ToArray());
        void U32(uint v) => o.AddRange(BitConverter.GetBytes(v));
        U32(2); U32(x); U32(x + 2); U32(0); U32(1); U32(5); U32(skip);
        o.AddRange(new byte[96]);
        U32(32);
        var archive = new byte[32];
        archive[10] = archiveByte;
        o.AddRange(archive);
        o.AddRange(new byte[0x48 + 2 + 16 + 2]);
        U32(1); U32(0x51); o.AddRange(new byte[0x4C]);
        return o.ToArray();
    }

    private static readonly byte[] Ten = Enumerable.Range(0, 10).Select(i => (byte)i).ToArray();

    // One sync record from each of `slots` at game time `time`, judged right away.
    private static List<(byte Slot, string Why)> Round(SyncVote vote, IEnumerable<byte> slots, uint time, Func<byte, uint> state, long ms)
    {
        foreach (var s in slots) vote.Add(s, 10, state(s), time, ms);
        return vote.Judge(Ten, ms, s => $"slot {s}");
    }

    public static void Main()
    {
        // Game 2901 (prod 2026-11-11): slots 4 and 9 out of step from the opening faceoff. After a
        // whistle their games send records at other game times than everyone else's.
        var vote = new SyncVote();
        long ms = 0;
        Check(Round(vote, Ten, 957, s => s is 4 or 9 ? 0xAu : 0xBu, ms).Count == 0, "outvoted, not dropped at once");
        var majority = Ten.Where(s => s is not (4 or 9)).ToArray();
        var dropped = new List<(byte Slot, string Why)>();
        for (uint t = 1287; ms < 70000; t += 330)
        {
            ms += 330;
            dropped.AddRange(Round(vote, majority, t, _ => 0xC, ms));      // everyone else, in step
            dropped.AddRange(Round(vote, new byte[] { 4, 9 }, t + 165, _ => 0xD, ms));  // their own times
        }
        Check(dropped.Select(d => d.Slot).OrderBy(s => s).SequenceEqual(new byte[] { 4, 9 }),
              $"both dropped after a minute of their own game ({string.Join(", ", dropped.Select(d => d.Slot))})");
        Check(dropped.All(d => d.Why.Contains("no record of its own")), "the reason says why");

        // A player out of step for a moment who agrees again is not dropped.
        vote = new SyncVote();
        ms = 0;
        Round(vote, Ten, 957, s => s == 4 ? 0xAu : 0xBu, ms);
        dropped.Clear();
        for (uint t = 1287; ms < 70000; t += 330)
        {
            ms += 330;
            dropped.AddRange(Round(vote, Ten, t, _ => 0xC, ms));
        }
        Check(dropped.Count == 0, "back in step, never dropped");

        // Records at the same times that keep disagreeing: dropped after a minute, as before.
        vote = new SyncVote();
        ms = 0;
        dropped.Clear();
        for (uint t = 957; ms < 61000; t += 330, ms += 330)
            dropped.AddRange(Round(vote, Ten, t, s => s == 7 ? 0xAu : 0xBu, ms));
        Check(dropped.Count == 1 && dropped[0].Slot == 7 && !dropped[0].Why.Contains("no record"), "outvoted for a minute");

        // A player never out of step who skips a record is left alone.
        vote = new SyncVote();
        ms = 0;
        dropped.Clear();
        for (uint t = 957; ms < 70000; t += 330, ms += 330)
            dropped.AddRange(Round(vote, t % 2 == 0 ? majority : Ten, t, _ => 0xB, ms));
        Check(dropped.Count == 0, "missing records alone drop nobody");

        // Faceoff checkpoints: copies that agree, and two that loaded a different archive.
        var compare = new CheckpointCompare();
        for (int i = 0; i < 10; i++) compare.Add($"p{i}", Checkpoint(465, skip: 2, archiveByte: i is 4 or 9 ? (byte)7 : (byte)0), 0);
        compare.Add("p0", Checkpoint(800, skip: 2, archiveByte: 0), 0);
        compare.Add("p1", Checkpoint(800, skip: 2, archiveByte: 0), 0);
        var lines = compare.Judge(10, 100);
        Check(lines.Count == 1 && lines[0].StartsWith("C1 record 465: 10 copies differ in archive (p0,p1,p2,p3,p5,p6,p7,p8 | p4,p9: 1 bytes differ, +A:00>07)"),
              "the archive part and who: " + string.Join(" / ", lines));
        Check(!lines[0].Contains("skip counter"), "only the parts that differ");
        lines = compare.Judge(10, 6000);
        Check(lines.Count == 1 && lines[0] == "C1 record 800: 2 copies agree", "a faceoff not every copy sent is judged later: " + string.Join(" / ", lines));
        Check(CheckpointCompare.Parts(new byte[] { 1, 2, 3 }, out _) is null, "not a checkpoint");

        Console.WriteLine("sync vote tests passed");
    }
}

namespace NLog
{
    public sealed class Logger
    {
        public void Warn(string message) => Console.WriteLine("  WARN " + message);
        public void Info(string message) => Console.WriteLine("  INFO " + message);
    }

    public static class LogManager
    {
        public static Logger GetCurrentClassLogger() => new();
    }
}

namespace ZamboniDedicated.Protocol.Packets.SubPackets
{
    public sealed class PlayerInputSubPacket
    {
        public byte[] Payload { get; init; } = Array.Empty<byte>();
    }
}
