using System;
using System.Collections.Generic;
using System.Linq;
using ZamboniDedicated.Protocol;
using ZamboniGameServerProvider;

// Relay loss handling, lobby fragments, port use and the load deadline: LobbyFragmentGrouper, PortPool, LoadDeadline.
// "off" runs the lobby case through the relay as it forwards with NHL_DEDICATED_LOBBY_GROUP
// unset (each fragment as it arrives), which must fail.
internal static class RelayNetTests
{
    private const int Full = 4;

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    // The game appends fragments in arrival order with no sender field: every message a
    // recipient rebuilds must be one sender's fragments only, in that sender's order.
    private static void CheckWhole(List<(byte Sender, string Item)> forwarded)
    {
        byte? open = null;
        foreach (var (sender, item) in forwarded)
        {
            Check(open is null || open == sender, $"slot {sender}'s {item} landed inside slot {open}'s message");
            open = item.EndsWith("end") ? null : sender;
        }
    }

    public static void Main(string[] args)
    {
        bool off = args.Length > 0 && args[0] == "off";

        // Slot 1 sends a 3-fragment message, slot 2 a 2-fragment one and slot 3 a single
        // fragment, all arriving interleaved.
        var arrivals = new (byte Sender, string Item, int Length)[]
        {
            (1, "1a", Full), (2, "2a", Full), (3, "3end", 2), (1, "1b", Full), (2, "2end", 1), (1, "1end", 3),
        };
        var grouper = new LobbyFragmentGrouper<string>(Full);
        var forwarded = new List<(byte, string)>();
        foreach (var (sender, item, length) in arrivals)
            forwarded.AddRange(off ? [(sender, item)] : grouper.Add(sender, item, length, 0));
        CheckWhole(forwarded);
        Check(forwarded.Count == arrivals.Length && grouper.HeldCount == 0, "a fragment was lost or still held");
        foreach (byte slot in new byte[] { 1, 2, 3 })
            Check(forwarded.Where(f => f.Item1 == slot).Select(f => f.Item2).SequenceEqual(
                arrivals.Where(a => a.Sender == slot).Select(a => a.Item)), $"slot {slot}'s fragments reordered");
        Check(string.Join(",", forwarded.Select(f => f.Item2)) == "1a,1b,1end,2a,2end,3end", "unexpected order: " + string.Join(",", forwarded.Select(f => f.Item2)));

        // A message that never finishes (its sender left) holds the others for HoldLimitMs only.
        grouper = new LobbyFragmentGrouper<string>(Full);
        Check(grouper.Add(1, "1a", Full, 0).Count == 1, "an opening fragment was held");
        Check(grouper.Add(2, "2end", 1, 10).Count == 0, "another sender passed an open message");
        Check(grouper.Expire(LobbyFragmentGrouper<string>.HoldLimitMs - 1).Count == 0, "released early");
        var released = grouper.Expire(LobbyFragmentGrouper<string>.HoldLimitMs);
        Check(released.Count == 1 && released[0].Item == "2end" && grouper.HeldCount == 0, "not released at the hold limit");

        // A sender that keeps sending full fragments must not hold the others past the limit.
        grouper = new LobbyFragmentGrouper<string>(Full);
        grouper.Add(1, "1a", Full, 0);
        grouper.Add(2, "2end", 1, 10);
        int chattyReleased = 0;
        for (long t = 100; t <= 10000; t += 100)
        {
            grouper.Add(1, "1x", Full, t);
            chattyReleased += grouper.Expire(t).Count;
        }
        Check(chattyReleased > 0, "a chatty sender held another sender's fragment for 10 s");

        // Ports: the alert fires once at 80 % use and re-arms only after use drops below it.
        var pool = new PortPool(17600, 17610);
        var alerts = new List<int>();
        for (int i = 1; i <= 10; i++)
        {
            Check(pool.TryTake(out _, out bool alert), "a free port was refused");
            if (alert) alerts.Add(i);
        }
        Check(alerts.SequenceEqual(new[] { 8 }), "alerts at " + string.Join(",", alerts));
        Check(!pool.TryTake(out _, out bool full) && !full && pool.InUse == 10, "a full pool gave a port or alerted");
        pool.Return(17600);
        Check(pool.TryTake(out var again, out bool repeat) && again == 17600 && !repeat, "alerted again without dropping below 80 %");
        pool.Return(17600);
        pool.Return(17601);
        pool.Return(17602);
        Check(pool.InUse == 7 && pool.TryTake(out _, out repeat) && repeat, "the alert did not re-arm below 80 %");
        Check(new PortPool(17600, 17600).Capacity == 0 && !new PortPool(17600, 17600).TryTake(out _, out _), "an empty range gave a port");

        // Loading: no deadline before the first game loaded, then LimitMs for the rest.
        var load = new LoadDeadline();
        Check(!load.Expired(1_000_000), "expired before any game loaded");
        load.Ready(1000);
        load.Ready(5000);
        Check(!load.Expired(1000 + LoadDeadline.LimitMs - 1), "expired early");
        Check(load.Expired(1000 + LoadDeadline.LimitMs), "a later ready moved the deadline, or it never expired");

        Console.WriteLine("Relay net tests passed");
    }
}
