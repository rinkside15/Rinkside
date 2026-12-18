using System;
using System.Collections.Generic;
using System.Linq;
using ZamboniDedicated;

// SyncVote (online/zamboni/ZamboniDedicated/SyncVote.cs): who is out of step, and when a player
// out of step is dropped. NLog and the packet class are stubbed below.
internal static class SyncVoteTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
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
        // Failure cases for a vote whose contributors leave before WaitMs expires:
        // - no active contributor: indexing the empty group list must not crash the relay;
        // - one/two active contributors: departed records must not supply the three-voter quorum;
        // - a matching lone contributor must not clear an existing out-of-step run;
        // - three active contributors still make a valid vote despite departed records.
        // Written before changing SyncVote; the empty-vote case fails on the old implementation.
        DepartedVoters();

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

        Console.WriteLine("sync vote tests passed");
    }

    private static void DepartedVoters()
    {
        byte[] active = { 3, 4, 5 };
        for (int remaining = 0; remaining <= 3; ++remaining)
        {
            var vote = new SyncVote();
            var changes = new List<string>();
            vote.Changed = (slot, change) => changes.Add($"{slot}:{change}");
            for (byte slot = 0; slot < 3; ++slot) vote.Add(slot, 10, 0xA, 957, 0);
            for (byte i = 0; i < remaining; ++i)
                vote.Add(active[i], 10, i == 0 ? 0xBu : 0xCu, 957, 0);
            var dropped = vote.Judge(active, 2001, s => $"slot {s}");
            Check(dropped.Count == 0, "departures do not cause an immediate drop");
            Check(remaining == 3 ? changes.SequenceEqual(new[] { "3:out of step" }) : changes.Count == 0,
                  $"only active contributors supply quorum ({remaining} remain)");
        }

        var recovering = new SyncVote();
        var recovery = new List<string>();
        recovering.Changed = (slot, change) => recovery.Add($"{slot}:{change}");
        Round(recovering, Ten, 957, s => s == 3 ? 0xAu : 0xBu, 0);
        recovery.Clear();
        // Old records from departed slots plus slot 3's alone used to mark it recovered.
        foreach (byte slot in new byte[] { 0, 1, 2, 3 }) recovering.Add(slot, 10, 0xC, 1287, 100);
        recovering.Judge(active, 2201, s => $"slot {s}");
        Check(recovery.Count == 0, "one active voter cannot declare recovery");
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
