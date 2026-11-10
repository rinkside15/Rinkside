using System;
using System.Collections.Generic;
using System.Linq;
using System.Net;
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
        SharedKey();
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
        var home = IPAddress.Parse("192.0.2.1");
        var elsewhere = IPAddress.Parse("198.51.100.7");
        Check(Observers.TryLogin("@Observer999", now, home) == null, "an unknown name does not sign in");
        Check(Observers.TryLogin(ticket.Name, now, home) == null, "a minted name does not sign in before its relay hello");
        Observers.NoteHello(43, ticket.Name, home);
        Check(Observers.TryLogin(ticket.Name, now, home) == null, "a hello at another game's relay does not count");
        Observers.NoteHello(42, ticket.Name, home);
        Check(Observers.TryLogin(ticket.Name, now, elsewhere) == null, "nor does a sign-in from another address than the hello's");
        Check(Observers.TryLogin(ticket.Name.ToUpperInvariant(), now, home) == ticket, "the minted name signs in from its hello's address");
        Check(Observers.TryLogin(ticket.Name, now, home) == null, "once");
        Observers.NoteHello(42, other.Name, IPAddress.Parse("127.0.0.4"));
        Check(Observers.HelloFrom(other.Name, IPAddress.Loopback), "loopback addresses are one machine (the rig signs in from 127.0.0.1)");
        Check(Observers.TryLogin(other.Name, now + TimeSpan.FromHours(6), IPAddress.Loopback) == null, "not at or after its expiry");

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
        Set(game, "PendingObservers", new System.Collections.Concurrent.ConcurrentDictionary<string, DateTimeOffset>());
        typeof(ServerGame).GetField("_events", BindingFlags.Instance | BindingFlags.NonPublic)!.SetValue(game, new List<ServerGame.GameEvent>());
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

        Check(Refused(() => game.AddObserver(observer, false)) == Blaze3RpcError.GAMEMANAGER_ERR_PERMISSION_DENIED, "a peer-hosted game (no relay) takes no observer");
        Set(game, "Instance", new IpAddress { mIp = 0x7F000001, mPort = 17600 });
        var third = Player(3, "user_3");
        game.ReplicatedGamePlayers[3] = third.ToReplicatedGamePlayer(2, 7, true);
        Check(Refused(() => game.AddObserver(observer, false)) == Blaze3RpcError.GAMEMANAGER_ERR_GAME_FULL, "a player in the last slot leaves no room for an observer");
        var t0 = DateTimeOffset.FromUnixTimeSeconds(1_800_000_000);
        var data = game.ReplicatedGameData;
        data.mGameSettings = GameSettings.OpenToBrowsing | GameSettings.OpenToJoinByPlayer;
        data.mGameState = GameState.PRE_GAME;
        game.ReplicatedGameData = data;
        game.LobbySettings = data.mGameSettings;
        Check(Observers.Refusal(game, 50, false, t0) == 403, "mint: a full lobby needs the alias index (403)");
        Check(Observers.Refusal(game, 50, true, t0) == null, "mint: with the alias index it takes one");
        game.ReplicatedGamePlayers.TryRemove(3, out _);
        Check(Observers.Refusal(game, 50, false, t0) == null, "mint: a lobby with its last slot free takes one");
        data.mGameSettings = GameSettings.OpenToInvites;
        game.ReplicatedGameData = data;
        game.LobbySettings = data.mGameSettings;
        Check(Observers.Refusal(game, 50, false, t0) == 403, "mint: an invite-only game refuses spectators (403)");
        data.mGameSettings = GameSettings.OpenToJoinByPlayer;
        data.mGameState = GameState.POST_GAME;
        game.ReplicatedGameData = data;
        game.LobbySettings = data.mGameSettings;
        Check(Observers.Refusal(game, 50, false, t0) == 409, "mint: an ended game (409)");
        data.mGameState = GameState.IN_GAME;
        data.mGameSettings = 0;  // the host closes the game for the match
        game.ReplicatedGameData = data;
        Check(Observers.Refusal(game, 50, false, t0) == null, "mint: a match in progress takes one, closed for the match as it is");
        // A lobby Drop-In (Club Rules on) carries Ranked into every settings change, its match's
        // close too: that close is not the lobby's settings.
        game.NoteSettings(GameSettings.OpenToBrowsing | GameSettings.OpenToJoinByPlayer | GameSettings.Ranked);
        game.NoteSettings(GameSettings.Ranked);
        Check(Observers.Refusal(game, 50, false, t0) == null, "mint: a Drop-In match, closed with Ranked kept, takes one");
        game.NoteSettings(GameSettings.OpenToInvites | GameSettings.Ranked);
        Check(Observers.Refusal(game, 50, false, t0) == 403, "mint: an invite-only Drop-In refuses spectators (403)");
        game.NoteSettings(GameSettings.OpenToBrowsing | GameSettings.OpenToJoinByPlayer);
        Observers.Mint("test-key", 7, t0, game: game);
        Check(Observers.Refusal(game, 1, false, t0) == 429 && Observers.Refusal(game, 1, false, t0 + Observers.PendingWindow) == null,
              "mint: a pending ticket holds a place for a while (429 at the cap)");
        game.NoteState(GameState.PRE_GAME, GameState.IN_GAME);
        data.mGameState = GameState.PRE_GAME;
        game.ReplicatedGameData = data;
        Check(Observers.Mode(game) == "teamplay", "mode: a game without OSDK_gameMode is team play");

        bool spaceBefore = game.HasSpaceForPlayer();
        observer.Observer = new ObserverTicket("@Observer1", "", 7, t0, t0 + Observers.Lifetime);
        data.mGameState = GameState.IN_GAME;
        game.ReplicatedGameData = data;
        try { game.AddObserver(observer, false); }
        catch (NullReferenceException) { }  // its setup notification has no live connection here
        Check(game.Observers.TryGetValue(9, out var entry), "the observer joins the game's observers");
        Check(entry.Entry.mSlotId == 2 && entry.Entry.mPlayerAttribs["_GI"] == "1" && entry.Entry.mPlayerAttribs.Count == 1,
              $"in the last slot ({entry.Entry.mSlotId}) with its side pinned to _GI 1");
        Check(game.Watchers().Select(w => w.UserIdentification.mAccountId).OrderBy(i => i).SequenceEqual(new long[] { 1, 2, 9 }),
              "the watchers are the players and the observer");
        Check(!game.ServerPlayers.ContainsKey(9) && !game.ReplicatedGamePlayers.ContainsKey(9), "the observer is no player and has no roster entry");
        Check(observer.Observer.Replay is { Count: 1 } r && r[0] is ServerGame.StateChanged { From: GameState.PRE_GAME, To: GameState.IN_GAME },
              "joining mid-match, it is set up as the lobby was and the change to IN_GAME follows");
        Check(game.SinceLobby(GameState.IN_GAME) is [ServerGame.StateChanged { Roster.Count: 2 }],
              "the roster as the match began goes with it (a player who left since is in it, then leaves)");
        Check(game.Watchers().Count() == 3 && game.ReplicatedGamePlayers.Count == 2, "it is no player");
        Check(spaceBefore && !game.HasSpaceForPlayer() && game.PlayerCapacity() == 2, "its slot is no player's place (C7)");
        var free = typeof(ServerGame).GetMethod("FirstFreeSlotId", BindingFlags.Instance | BindingFlags.NonPublic)!;
        Check(Refused(() => { try { free.Invoke(game, null); } catch (TargetInvocationException e) { throw e.InnerException!; } }) ==
              Blaze3RpcError.GAMEMANAGER_ERR_GAME_FULL, "a joining player is never given the observer's index");
        game.Observers.Clear();
        var aliased = Player(10, "@Observer2");
        aliased.Observer = new ObserverTicket("@Observer2", "", 7, t0, t0 + Observers.Lifetime);
        try { game.AddObserver(aliased, true); }
        catch (NullReferenceException) { }
        Check(game.Observers.TryGetValue(10, out var alias) && alias.Entry.mSlotId == 12 && game.PlayerCapacity() == 3,
              "with the alias the observer is index 12 and every slot stays the players'");
    }

    // Blaze mints tickets with its config's ObserverKey; its relays (ObserverStream.Open) read only
    // NHL_DEDICATED_OBSERVER_KEY. A key in the file alone left every relay without a spectator
    // port, so spectators hung on Loading (production, 2026-11-07).
    private static void SharedKey()
    {
        const string Var = "NHL_DEDICATED_OBSERVER_KEY";
        Environment.SetEnvironmentVariable(Var, null);
        var fromFile = new ZamboniConfig { ObserverKey = "file-key" };
        Observers.ShareKey(fromFile);
        var stream = ObserverStream.Open(IPAddress.Loopback, 0, 0, System.Diagnostics.Stopwatch.StartNew(), null, "");
        Check(stream != null && Environment.GetEnvironmentVariable(Var) == "file-key",
              "a key in the config file reaches the relays: they open a spectator port");
        stream?.Close();

        Environment.SetEnvironmentVariable(Var, "env-key");
        var fromEnv = new ZamboniConfig();
        Observers.ShareKey(fromEnv);
        Check(fromEnv.ObserverKey == "env-key", "no key in the file: Blaze takes the relays' variable");

        Environment.SetEnvironmentVariable(Var, "stale-key");
        var both = new ZamboniConfig { ObserverKey = "file-key" };
        Observers.ShareKey(both);
        Check(Environment.GetEnvironmentVariable(Var) == "file-key", "both set: the relays use the key Blaze mints with");
        Environment.SetEnvironmentVariable(Var, null);
    }

    private static Blaze3RpcError? Refused(Action action)
    {
        try { action(); return null; }
        catch (BlazeRpcException e) { return (Blaze3RpcError)e.ErrorCode; }
    }
}
