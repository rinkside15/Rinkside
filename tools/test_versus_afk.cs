using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Authentication;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using BlazeCommon;

// Stand-in Versus players for test_versus_afk.ps1, against a real peer-hosted Blaze server. A player
// away from the game whose opponent leaves team select must not be matched again: the search
// their game starts by itself (prod: about 5 s later) is refused, and a lobby they host alone is
// not filled. Prints "ok <check>" / "FAIL <check>"; exit code = failures.
internal static class VersusAfk
{
    private const string Protocol = "NHL16_1.00";
    private static string _host = "";
    private static int _port, _failures;
    private static ulong _xuid = 5000;

    private static void Check(bool ok, string what)
    {
        if (!ok) _failures++;
        Console.WriteLine((ok ? "ok   " : "FAIL ") + what);
    }

    private sealed class Games : GameManagerBase.Client
    {
        public Games(BlazeClientConnection c) : base(c) { }
        public ulong Game;
        public long Host;
        public readonly ConcurrentQueue<string> Events = new();

        public override Task OnNotifyGameSetupAsync(NotifyGameSetup n)
        {
            Host = n.mGameData.mPlatformHostInfo.mPlayerId;
            Game = n.mGameData.mGameId;
            Events.Enqueue("setup " + n.mGameData.mGameId);
            return Task.CompletedTask;
        }
        public override Task OnNotifyGameRemovedAsync(NotifyGameRemoved n) { Events.Enqueue("removed " + n.mGameId); return Task.CompletedTask; }
        public override Task OnNotifyPlayerRemovedAsync(NotifyPlayerRemoved n) { Events.Enqueue($"player removed {n.mPlayerId}"); return Task.CompletedTask; }
        public override Task OnNotifyMatchmakingFailedAsync(NotifyMatchmakingFailed n) { Events.Enqueue("search failed " + n.mMatchmakingResult); return Task.CompletedTask; }
        public override Task OnNotifyPlayerJoinCompletedAsync(NotifyPlayerJoinCompleted n) => Task.CompletedTask;
        public override Task OnNotifyPlayerJoiningAsync(NotifyPlayerJoining n) => Task.CompletedTask;
        public override Task OnNotifyGamePlayerStateChangeAsync(NotifyGamePlayerStateChange n) => Task.CompletedTask;
    }

    private sealed class Player
    {
        public string Name = "";
        public long Id;
        public Games Gm = null!;
        public ProtoFireConnection Connection = null!;
    }

    private static async Task<Player> SignIn(string name)
    {
        // Not ProtoFireConnection.ConnectAsync: its Dns.GetHostEntry("127.0.0.1") can answer another of the PC's addresses.
        var socket = new System.Net.Sockets.Socket(System.Net.Sockets.SocketType.Stream, System.Net.Sockets.ProtocolType.Tcp);
        await socket.ConnectAsync(System.Net.IPAddress.Parse(_host), _port);
        var connection = new ProtoFireConnection(socket);
        connection.SetStream(new System.Net.Sockets.NetworkStream(socket, true));
        var client = Blaze3.CreateBlazeClientConnection(connection);
        var gm = new Games(client);
        var login = await new AuthenticationComponentBase.Client(client).XboxLoginAsync(
            new XboxLoginRequest { mEmail = "", mGamerTag = name, mXuid = ++_xuid });
        return new Player { Name = name, Id = login.mSessionInfo.mBlazeUserId, Gm = gm, Connection = connection };
    }

    // A ranked/unranked Versus quick match search as the game makes it (mode 1, 2 players).
    private static async Task<string> Search(Player p)
    {
        // A scenario's players share a roster version, so scenarios never meet in the queue.
        var roster = p.Name[..p.Name.LastIndexOf('_')];
        try
        {
            await p.Gm.StartMatchmakingAsync(new StartMatchmakingRequest
            {
                mCriteriaData = new MatchmakingCriteriaData
                {
                    mGameSizeRulePrefs = new GameSizeRulePrefs { mMaxPlayerCapacity = 2, mMinPlayerCount = 2, mMinFitThresholdName = "" },
                    mGenericRulePrefsList = new List<GenericRulePrefs>
                    {
                        new() { mRuleName = "OSDK_gameMode", mDesiredValues = new List<string> { "1" }, mMinFitThresholdName = "" },
                        new() { mRuleName = "OSDK_rosterVersion", mDesiredValues = new List<string> { roster }, mMinFitThresholdName = "" },
                    }
                },
                // Open to matchmaking, as the game's: a lobby that loses its guest is filled again (prod "joins open game").
                mGameSettings = GameSettings.OpenToMatchmaking,
                mGameName = "", mGameProtocolVersionString = Protocol, mMaxPlayerCapacity = 2,
                mNetworkTopology = GameNetworkTopology.CLIENT_SERVER_PEER_HOSTED
            });
            return "ok";
        }
        catch (BlazeRpcException e) { return ((Blaze3RpcError)e.ErrorCode).ToString(); }
    }

    private static async Task<bool> Until(Func<bool> test, int seconds)
    {
        var end = DateTime.UtcNow.AddSeconds(seconds);
        while (DateTime.UtcNow < end) { if (test()) return true; await Task.Delay(200); }
        return test();
    }

    // Two fresh players matched into one game: (host, guest, game id).
    private static async Task<(Player host, Player guest, ulong game)> Match(string tag)
    {
        var a = await SignIn(tag + "_a");
        var b = await SignIn(tag + "_b");
        Check(await Search(a) == "ok" && await Search(b) == "ok", $"{tag}: both search");
        var matched = await Until(() => a.Gm.Game != 0 && a.Gm.Game == b.Gm.Game, 15);
        Check(matched, $"{tag}: matched into one game");
        var host = a.Gm.Host == a.Id ? a : b;
        return (host, host == a ? b : a, a.Gm.Game);
    }

    private static Task Leave(Player p, ulong game) =>
        p.Gm.RemovePlayerAsync(new RemovePlayerRequest { mGameId = (uint)game, mPlayerId = p.Id, mPlayerRemovedReason = PlayerRemovedReason.PLAYER_LEFT });

    public static async Task<int> Main(string[] args)
    {
        (_host, _port) = (args[0], int.Parse(args[1]));

        // 1. The host backs out of team select; the guest is away. Its game searches by itself.
        {
            var (host, afk, game) = await Match("hostleaves");
            await Leave(host, game);
            Check(await Until(() => afk.Gm.Events.Contains("removed " + game), 5), "hostleaves: the guest's game is removed");
            await Task.Delay(5000);  // the game's own search comes about 5 s later
            Check(await Search(afk) == "GAMEMANAGER_ERR_MATCHMAKING_NO_JOINABLE_GAMES", "hostleaves: the away guest's automatic search is refused");
            var other = await SignIn("hostleaves_c");
            await Search(other);
            await Task.Delay(11000);
            Check(other.Gm.Game == 0, "hostleaves: a new searcher is not matched with the away guest");
            Check(await Search(afk) == "ok", "hostleaves: the guest's next search (its own) is taken");
            Check(await Until(() => other.Gm.Game != 0 && other.Gm.Game == afk.Gm.Game && afk.Gm.Game != game, 15),
                "hostleaves: ... and matches");
        }

        // 2. The guest backs out; the host is away and stays alone in its lobby.
        {
            var (afk, guest, game) = await Match("guestleaves");
            await Leave(guest, game);
            Check(await Until(() => afk.Gm.Events.Contains($"player removed {guest.Id}"), 5), "guestleaves: the host hears the guest left");
            var other = await SignIn("guestleaves_c");
            Check(await Search(other) == "ok", "guestleaves: a new player searches");
            await Task.Delay(11000);
            Check(other.Gm.Game != game, "guestleaves: the new searcher is not put into the away host's lobby");
            Check(await Search(guest) == "ok", "guestleaves: the player who left searches again");
            Check(await Until(() => other.Gm.Game != 0 && other.Gm.Game == guest.Gm.Game, 15),
                "guestleaves: the two active players are matched");
        }

        // 3. The host's game reports its link to the away guest lost (prod games 3337/3338).
        {
            var (host, afk, game) = await Match("dropped");
            await host.Gm.UpdateMeshConnectionAsync(new UpdateMeshConnectionRequest
            {
                mGameId = (uint)game,
                mMeshConnectionStatusList = new List<PlayerConnectionStatus>
                    { new() { mTargetPlayer = afk.Id, mPlayerNetConnectionStatus = PlayerNetConnectionStatus.DISCONNECTED } }
            });
            Check(await Until(() => afk.Gm.Events.Contains($"player removed {afk.Id}"), 5), "dropped: the guest is removed");
            await Task.Delay(5000);
            Check(await Search(afk) == "GAMEMANAGER_ERR_MATCHMAKING_NO_JOINABLE_GAMES", "dropped: the dropped guest's automatic search is refused");
            var other = await SignIn("dropped_c");
            Check(await Search(other) == "ok", "dropped: a new player searches");
            Check(await Until(() => other.Gm.Game == game, 15), "dropped: ... and joins the active host's lobby");
        }

        Console.WriteLine(_failures == 0 ? "PASS" : $"FAILED {_failures}");
        return _failures;
    }
}
