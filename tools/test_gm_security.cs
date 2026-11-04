using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Threading.Tasks;
using Zamboni3;

internal static class GameManagerSecurityTests
{
    private static int _failures;

    private static void Check(bool condition, string message)
    {
        if (condition) return;
        ++_failures;
        Console.WriteLine("FAIL: " + message);
    }

    private const long Host = 1, Guest = 2, Stranger = 3, DedicatedHost = 123;

    // A join through GameJoin.AddAsync into a game whose members are given: the game's two
    // maps and the player's session game list afterwards, and whether the join threw.
    private static async Task<(ConcurrentDictionary<long, string> players, ConcurrentDictionary<long, int> roster, bool listed, bool threw)>
        Join(long id, bool rollBack, bool failEntry = false, bool failReserve = false, params long[] members)
    {
        var players = new ConcurrentDictionary<long, string>();
        var roster = new ConcurrentDictionary<long, int>();
        foreach (var m in members) { players[m] = "member"; roster[m] = (int)m; }
        var listed = Array.IndexOf(members, id) >= 0;
        var threw = false;
        try
        {
            await GameJoin.AddAsync(players, roster, id, "joiner", joined => listed = joined,
                () => failEntry ? throw new InvalidOperationException("no free slot") : 7,
                () =>
                {
                    // The relay reservation reads the joiner's slot from the roster.
                    Check(roster.ContainsKey(id), "reservation ran before the roster entry was added");
                    return failReserve ? Task.FromException(new InvalidOperationException("relay refused")) : Task.CompletedTask;
                },
                rollBack);
        }
        catch (InvalidOperationException) { threw = true; }
        return (players, roster, listed, threw);
    }

    private static async Task JoinTests()
    {
        var ok = await Join(Guest, rollBack: true, members: Host);
        Check(!ok.threw && ok.players.ContainsKey(Guest) && ok.roster[Guest] == 7 && ok.listed, "a join that works adds the player");

        // Security fix 3: the relay refusing the slot (GAME_FULL) used to leave the player half-added.
        var refused = await Join(Guest, rollBack: true, failReserve: true, members: Host);
        Check(refused.threw, "a refused join still reports its error");
        Check(!refused.players.ContainsKey(Guest), "a refused join leaves the player among the game's members");
        Check(!refused.roster.ContainsKey(Guest), "a refused join leaves the player in the game's roster");
        Check(!refused.listed, "a refused join leaves the game in the player's session");
        Check(refused.players.ContainsKey(Host) && refused.roster.ContainsKey(Host), "a refused join removed someone else");

        var full = await Join(Guest, rollBack: true, failEntry: true, members: Host);
        Check(full.threw && !full.players.ContainsKey(Guest) && !full.roster.ContainsKey(Guest) && !full.listed,
            "a join with no free slot leaves the player half-added");

        var again = await Join(Guest, rollBack: true, failReserve: true, members: new[] { Host, Guest });
        Check(again.threw && again.players.ContainsKey(Guest) && again.roster[Guest] == (int)Guest && again.listed,
            "a failed second join takes a member out of their game");

        var old = await Join(Guest, rollBack: false, failReserve: true, members: Host);
        Check(old.threw && old.players.ContainsKey(Guest) && old.roster.ContainsKey(Guest),
            "RollBackFailedJoins off no longer keeps the old behaviour");
    }

    private static void PolicyTests()
    {
        // Security fix 1.
        Check(BlazePolicy.HostOnly(member: false, privileged: false) != null, "a stranger may change a game");
        Check(BlazePolicy.HostOnly(member: true, privileged: false) != null, "a member who is not host or admin may change a game");
        Check(BlazePolicy.HostOnly(member: true, privileged: true) == null, "the host may not change its game");

        Check(BlazePolicy.RemovePlayer(Guest, Guest, member: true, privileged: false) == null, "a player may not leave");
        Check(BlazePolicy.RemovePlayer(Stranger, Stranger, member: false, privileged: false) != null, "a stranger may remove itself from a game");
        Check(BlazePolicy.RemovePlayer(Stranger, Host, member: false, privileged: false) != null, "a stranger may remove the host");
        Check(BlazePolicy.RemovePlayer(Guest, Host, member: true, privileged: false) != null, "a guest may remove the host");
        Check(BlazePolicy.RemovePlayer(Host, Guest, member: true, privileged: true) == null, "the host may not kick");

        Check(BlazePolicy.MeshReport(Stranger, Stranger, Host, member: false, disconnected: false) != null, "a stranger may report connections");
        Check(BlazePolicy.MeshReport(Stranger, Host, Host, member: false, disconnected: true) != null, "a stranger may drop the host");
        Check(BlazePolicy.MeshReport(Guest, Host, Host, member: true, disconnected: false) == null, "a guest may not report it reached the host");
        Check(BlazePolicy.MeshReport(Guest, Host, Host, member: true, disconnected: true) == null, "a guest may not report losing the host");
        Check(BlazePolicy.MeshReport(Guest, Guest, Host, member: true, disconnected: true) == null, "a guest may not report its own loss");
        Check(BlazePolicy.MeshReport(Host, Guest, Host, member: true, disconnected: true) == null, "the host may not report losing a guest");
        Check(BlazePolicy.MeshReport(Guest, Stranger, Host, member: true, disconnected: true) != null, "a guest may drop another guest");
        Check(BlazePolicy.MeshReport(Guest, Stranger, DedicatedHost, member: true, disconnected: true) != null,
            "a guest of a dedicated game may drop another guest");

        // Security fix 13.
        Check(BlazePolicy.IsReservedName("@referee"), "an '@' name is not reserved");
        Check(!BlazePolicy.IsReservedName("Player1") && !BlazePolicy.IsReservedName("a@b") && !BlazePolicy.IsReservedName(""),
            "an ordinary name is reserved");
    }

    private static async Task EmptyTests()
    {
        // A failed join into a game with no members must tear the game down.
        var emptied = 0;
        var players = new ConcurrentDictionary<long, string>();
        var roster = new ConcurrentDictionary<long, int>();
        try
        {
            await GameJoin.AddAsync(players, roster, Host, "creator", _ => { }, () => 1,
                () => Task.FromException(new InvalidOperationException("provider")), true, () => ++emptied);
        }
        catch (InvalidOperationException) { }
        Check(emptied == 1, "a failed join into an empty game did not tear it down");

        emptied = 0;
        players[Host] = "member"; roster[Host] = 1;
        try
        {
            await GameJoin.AddAsync(players, roster, Guest, "joiner", _ => { }, () => 2,
                () => Task.FromException(new InvalidOperationException("provider")), true, () => ++emptied);
        }
        catch (InvalidOperationException) { }
        Check(emptied == 0, "a failed join tore down a game that still has members");
    }

    private static void HelperTests()
    {
        Check(BlazePolicy.Privileged(Host, new long[] { Host }, 0, 0), "an admin is not privileged");
        Check(BlazePolicy.Privileged(Guest, null, Guest, 0) && BlazePolicy.Privileged(Guest, null, 0, Guest), "a host is not privileged");
        Check(!BlazePolicy.Privileged(Guest, new long[] { Host }, DedicatedHost, 0), "a guest of a dedicated game is privileged");
        Check(BlazePolicy.DigitsOnly("1") == "1" && BlazePolicy.DigitsOnly("1\nx") == "?" && BlazePolicy.DigitsOnly(null) == "?",
            "a game mode is not sanitised");
    }

    public static async Task<int> Main()
    {
        await JoinTests();
        await EmptyTests();
        PolicyTests();
        HelperTests();
        Console.WriteLine(_failures == 0 ? "GameManager security tests passed" : _failures + " failed");
        return _failures == 0 ? 0 : 1;
    }
}
