using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using BlazeCommon;
using Zamboni3;
using ZamboniDedicated;
using ZProtocol;

// Blaze's observers (docs/netcode-research/observer-spec.md, 4.5): tickets and the token vector,
// the observer's roster, and a game's watchers against its player-only paths. Runs the built
// blazeserver.dll; nothing touches Program, a database, the network or a game server.
internal static class ObserverTests
{
    private static int _failures;

    private static void Check(bool ok, string what)
    {
        if (!ok) { _failures++; Console.WriteLine("FAIL " + what); }
        else Console.WriteLine("ok   " + what);
    }

    public static int Main()
    {
        Tickets();
        GameWatchers();
        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
    }

    private static void Tickets()
    {
        Check(ObserverToken.Make("test-key", 42, 1900000000, "@Observer1") == "42:1900000000:cce8e2818def94c061161900bf40dd46:@Observer1",
              "token vector");
        var now = DateTimeOffset.FromUnixTimeSeconds(1_800_000_000);
        var ticket = Observers.Mint("test-key", 42, now);
        Check(ticket.Name.StartsWith("@Observer") && ticket.GameId == 42 && ticket.Expires == now + TimeSpan.FromHours(6), "a ticket: '@' name, game, 6 h");
        Check(ObserverToken.Check("test-key", ticket.Token, 42, now.ToUnixTimeSeconds(), out var name) == null && name == ticket.Name,
              "its token is good at the relay of its game");
        Check(ObserverToken.Check("test-key", ticket.Token, 43, now.ToUnixTimeSeconds(), out _) == "wrong-game", "and refused by another game's relay");
        var other = Observers.Mint("test-key", 42, now);
        Check(other.Name != ticket.Name, "every ticket has its own name");
        Check(ObserverToken.Check("test-key", ticket.Token.Replace(ticket.Name, other.Name), 42, now.ToUnixTimeSeconds(), out _) == "bad-token",
              "a token under another name is refused");
        Check(Observers.TryLogin("@Observer999", now) == null, "an unknown name does not sign in");
        Check(Observers.TryLogin(ticket.Name.ToUpperInvariant(), now) == ticket, "the minted name signs in");
        Check(Observers.TryLogin(ticket.Name, now) == null, "once");
        Check(Observers.TryLogin(other.Name, now + TimeSpan.FromHours(6)) == null, "not at or after its expiry");

        var roster = Observers.Roster(new[] { (Name: "c", Slot: 2), ("a", 0), ("b", 1) }, p => p.Item2, ("obs", 11));
        Check(string.Join(",", roster.Select(r => r.Item1)) == "a,b,c,obs", "the observer's roster: players by slot, then itself");
    }

    // A game made without its constructor (which needs Program's database and the provider).
    private static void Set(object target, string property, object? value) =>
        target.GetType().GetField($"<{property}>k__BackingField", BindingFlags.Instance | BindingFlags.NonPublic)!.SetValue(target, value);

    private static ServerPlayer Player(long id, string name)
    {
        var player = (ServerPlayer)RuntimeHelpers.GetUninitializedObject(typeof(ServerPlayer));
        player.UserIdentification = new UserIdentification { mAccountId = id, mBlazeId = id, mName = name };
        player.ExtendedData = new UserSessionExtendedData();
        return player;
    }

    private static void GameWatchers()
    {
        var game = (ServerGame)RuntimeHelpers.GetUninitializedObject(typeof(ServerGame));
        Set(game, "ServerPlayers", new System.Collections.Concurrent.ConcurrentDictionary<long, ServerPlayer>());
        Set(game, "Observers", new System.Collections.Concurrent.ConcurrentDictionary<long, (ServerPlayer, ReplicatedGamePlayer)>());
        game.ReplicatedGamePlayers = new();
        game.ReplicatedGameData = new ReplicatedGameData { mGameId = 7, mSlotCapacities = new List<ushort> { 0, 3 } };
        Set(game, "ZamboniTopology", ZamboniTopology.Dedicated);

        foreach (var (id, slot) in new[] { (1L, (byte)1), (2L, (byte)0) })
        {
            var p = Player(id, "user_" + id);
            game.ServerPlayers[id] = p;
            game.ReplicatedGamePlayers[id] = p.ToReplicatedGamePlayer(slot, 7, true);
        }
        var observer = Player(9, "@Observer1");

        Check(Refused(() => game.AddObserver(observer)) == Blaze3RpcError.GAMEMANAGER_ERR_PERMISSION_DENIED, "a peer-hosted game (no relay) takes no observer");
        Set(game, "Instance", new IpAddress { mIp = 0x7F000001, mPort = 17600 });
        var third = Player(3, "user_3");
        game.ReplicatedGamePlayers[3] = third.ToReplicatedGamePlayer(2, 7, true);
        Check(Refused(() => game.AddObserver(observer)) == Blaze3RpcError.GAMEMANAGER_ERR_GAME_FULL, "a player in the last slot leaves no room for an observer");
        game.ReplicatedGamePlayers.TryRemove(3, out _);

        bool spaceBefore = game.HasSpaceForPlayer();
        try { game.AddObserver(observer); }
        catch (NullReferenceException) { }  // its setup notification has no live connection here
        Check(game.Observers.TryGetValue(9, out var entry), "the observer joins the game's observers");
        Check(entry.Entry.mSlotId == 2 && entry.Entry.mPlayerAttribs["_GI"] == "1" && entry.Entry.mPlayerAttribs.Count == 1,
              $"in the last slot ({entry.Entry.mSlotId}) with its side pinned to _GI 1");
        Check(game.Watchers().Select(w => w.UserIdentification.mAccountId).OrderBy(i => i).SequenceEqual(new long[] { 1, 2, 9 }),
              "the watchers are the players and the observer");
        Check(!game.ServerPlayers.ContainsKey(9) && !game.ReplicatedGamePlayers.ContainsKey(9), "the observer is no player and has no roster entry");
        Check(game.HasSpaceForPlayer() == spaceBefore && spaceBefore, "it takes no player's place");
        var free = typeof(ServerGame).GetMethod("FirstFreeSlotId", BindingFlags.Instance | BindingFlags.NonPublic)!;
        Check((byte)free.Invoke(game, null)! == 2, "its slot stays open to a joining player (a full lobby is A2-12, left for later)");
    }

    private static Blaze3RpcError? Refused(Action action)
    {
        try { action(); return null; }
        catch (BlazeRpcException e) { return (Blaze3RpcError)e.ErrorCode; }
    }
}
