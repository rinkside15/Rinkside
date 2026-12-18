#nullable enable
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;
using Tdf;
using ZamboniDedicated;
using ZProtocol;
using Notification = Blaze3SDK.Components.MessagingComponentBase.MessagingComponentNotification;

namespace Zamboni3.Components.Blaze;

// Vote kick, Online Team Play only: OSDK_gameMode 3 on a dedicated relay (matchmade Team Play and
// lobby Team Play sessions, whatever their OTP Club Rules), never EASHL club games (5) or Versus.
// The game's players talk to it over the chat transport (MessagingComponent): type 'vkck', the
// line in attribute 0xFF02 (online/client/match/vote_kick.cpp on the game side).
//   game -> server: "side\t<0|1>" (its own side, at each match setup), "start\t<gamertag>", "yes", "no"
//   server -> game: "vote\t<target>\t<starter>\t<yes>\t<needed>\t<seconds left>\t<your vote: 0 none, 1 yes, 2 no, 3 you are the target>"
//                   "passed\t<target>", "failed\t<target>\t<why>", "refused\t<why>"
// The vote is the server's and stays inside one team: a player can only start a vote against a
// player on their own side (each copy reports its side, online/client/match/vote_kick.cpp), every other player on
// that side is a voter, the starter votes yes, and the target goes only when every voter still in
// the game said yes (one no, the target leaving or 30 s without everyone ends it). Only the voters
// and the target see the vote; the other team hears only that a player was voted out. The game's relay then drops the target as its lag
// kick does (Disconnect, roster update, PlayerLeaving -> Blaze removes them); a target the relay
// does not have (still in the lobby) is removed from the Blaze game here.
internal static class VoteKick
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public const uint VoteType = 0x766B636B;  // 'vkck'
    private static readonly TimeSpan VoteTime = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan StarterCooldown = TimeSpan.FromSeconds(60);
    // The relay drops the target at once; this is how long Blaze waits for its PlayerLeaving.
    private static readonly TimeSpan RelayGrace = TimeSpan.FromSeconds(3);
    // Voters besides the target: a team needs 3 players for a vote, so one player alone can't
    // remove their only teammate.
    private const int MinVoters = 2;

    private sealed class Vote
    {
        public required ulong GameId;
        public required long Target;  // account ids
        public required string TargetName;
        public required string StarterName;
        public required HashSet<long> Voters;  // the target's teammates
        public required HashSet<long> Audience;  // the voters and the target (who see the vote)
        public readonly Dictionary<long, bool> Ballots = new();
        public required DateTime Ends;
        public Timer? Timer;
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<ulong, Vote> Votes = new();
    private static readonly Dictionary<long, DateTime> StarterRefusedUntil = new();
    // Each player's side (0 or 1) in the game they reported it in.
    private static readonly Dictionary<long, (ulong GameId, int Side)> Sides = new();

    // Under Lock. -1: unknown (not reported in this game yet: the match has not been set up).
    private static int SideOf(ulong gameId, long accountId) =>
        Sides.TryGetValue(accountId, out var s) && s.GameId == gameId ? s.Side : -1;

    public static bool OnlineTeamPlay(ServerGame game) =>
        game.ZamboniTopology == ZamboniTopology.Dedicated &&
        game.ReplicatedGameData.mGameAttribs != null &&
        game.ReplicatedGameData.mGameAttribs.TryGetValue("OSDK_gameMode", out var mode) && mode == "3";

    // A 'vkck' line from a player (never an observer: MessagingComponent stops those).
    public static void Received(ServerPlayer sender, string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return;
        var game = ServerManager.GetServerGame(sender);
        if (game == null) return;
        var parts = text.Split('\t');
        switch (parts[0])
        {
            case "side" when parts.Length >= 2 && int.TryParse(parts[1], out var side) && side is 0 or 1:
                lock (Lock) Sides[sender.UserIdentification.mAccountId] = (game.ReplicatedGameData.mGameId, side);
                Logger.Info($"game {game.ReplicatedGameData.mGameId}: {sender.UserIdentification.mName} is on side {side}");
                break;
            case "start" when parts.Length >= 2:
                Start(game, sender, parts[1].Trim());
                break;
            case "yes":
            case "no":
                Ballot(game, sender, parts[0] == "yes");
                break;
        }
    }

    private static void Start(ServerGame game, ServerPlayer starter, string targetName)
    {
        var starterId = starter.UserIdentification.mAccountId;
        string? refusal = null;
        Vote? vote = null;
        var gameId = game.ReplicatedGameData.mGameId;
        var target = game.ServerPlayers.Values.FirstOrDefault(p =>
            string.Equals(p.UserIdentification.mName, targetName, StringComparison.OrdinalIgnoreCase));
        lock (Lock)
        {
            if (!OnlineTeamPlay(game)) refusal = "Vote kick is only in Online Team Play.";
            else if (Votes.ContainsKey(gameId)) refusal = "A vote is already going on.";
            else if (target == null) refusal = $"No player called {targetName} in this game.";
            else if (target.UserIdentification.mAccountId == starterId) refusal = "You can't vote yourself out.";
            else if (SideOf(gameId, starterId) < 0) refusal = "Vote kick opens once the match has started.";
            else if (SideOf(gameId, target.UserIdentification.mAccountId) != SideOf(gameId, starterId))
                refusal = "You can only vote out a player on your team.";
            else if (Teammates(game, target.UserIdentification.mAccountId).Count < MinVoters)
                refusal = "Vote kick needs at least 3 players on your team.";
            else if (StarterRefusedUntil.TryGetValue(starterId, out var until) && DateTime.UtcNow < until)
                refusal = $"You can start another vote in {(int)Math.Ceiling((until - DateTime.UtcNow).TotalSeconds)} s.";
            else
            {
                var voters = Teammates(game, target.UserIdentification.mAccountId);
                vote = new Vote
                {
                    GameId = gameId,
                    Target = target.UserIdentification.mAccountId,
                    TargetName = target.UserIdentification.mName,
                    StarterName = starter.UserIdentification.mName,
                    Voters = voters,
                    Audience = voters.Append(target.UserIdentification.mAccountId).ToHashSet(),
                    Ends = DateTime.UtcNow + VoteTime
                };
                vote.Ballots[starterId] = true;
                Votes[gameId] = vote;
                StarterRefusedUntil[starterId] = DateTime.UtcNow + StarterCooldown;
                vote.Timer = new Timer(_ => Expire(gameId, vote), null, VoteTime, Timeout.InfiniteTimeSpan);
            }
        }
        if (refusal != null)
        {
            Logger.Info($"game {gameId}: vote kick from {starter.UserIdentification.mName} against '{targetName}' refused: {refusal}");
            Send(starter, $"refused\t{refusal}");
            return;
        }
        Logger.Info($"game {gameId}: {vote!.StarterName} started a vote to kick {vote.TargetName} ({vote.Voters.Count} voters)");
        Decide(game, vote);
    }

    // Under Lock: the players of the game on the same side as `target`, the target left out.
    private static HashSet<long> Teammates(ServerGame game, long target)
    {
        var gameId = game.ReplicatedGameData.mGameId;
        var side = SideOf(gameId, target);
        return game.ServerPlayers.Keys.Where(id => id != target && side >= 0 && SideOf(gameId, id) == side).ToHashSet();
    }

    // The players who see the vote: its voters and its target, those still in the game.
    private static List<ServerPlayer> AudienceOf(ServerGame game, Vote vote)
    {
        lock (Lock) return game.ServerPlayers.Values.Where(p => vote.Audience.Contains(p.UserIdentification.mAccountId)).ToList();
    }

    private static void Ballot(ServerGame game, ServerPlayer voter, bool yes)
    {
        Vote? vote;
        lock (Lock)
        {
            if (!Votes.TryGetValue(game.ReplicatedGameData.mGameId, out vote)) return;
            var id = voter.UserIdentification.mAccountId;
            if (!vote.Voters.Contains(id) || vote.Ballots.ContainsKey(id)) return;
            vote.Ballots[id] = yes;
        }
        Logger.Info($"game {vote.GameId}: {voter.UserIdentification.mName} voted {(yes ? "yes" : "no")} on kicking {vote.TargetName}");
        Decide(game, vote);
    }

    // A player left the game (ServerGame.RemoveParticipant): no longer a voter, or the target gone.
    public static void Left(ServerGame game, long accountId)
    {
        Vote? vote;
        lock (Lock)
        {
            if (!Votes.TryGetValue(game.ReplicatedGameData.mGameId, out vote)) return;
            if (accountId != vote.Target && !vote.Voters.Remove(accountId)) return;
        }
        if (accountId == vote.Target)
        {
            End(vote, "left");
            return;
        }
        Decide(game, vote);
    }

    private static void Expire(ulong gameId, Vote vote) => End(vote, "time ran out");

    // Removes the vote; false when it had ended already.
    private static bool Remove(Vote vote)
    {
        lock (Lock)
        {
            if (!Votes.TryGetValue(vote.GameId, out var current) || current != vote) return false;
            Votes.Remove(vote.GameId);
        }
        vote.Timer?.Dispose();
        return true;
    }

    private static bool End(Vote vote, string why)
    {
        if (!Remove(vote)) return false;
        Logger.Info($"game {vote.GameId}: vote to kick {vote.TargetName} failed: {why}");
        if (ServerManager.GetServerGame(vote.GameId) is { } game)
            foreach (var p in AudienceOf(game, vote))
                Send(p, $"failed\t{vote.TargetName}\t{why}");
        return true;
    }

    private static void Decide(ServerGame game, Vote vote)
    {
        int yes, needed;
        bool anyNo;
        lock (Lock)
        {
            vote.Voters.IntersectWith(game.ServerPlayers.Keys);
            yes = vote.Ballots.Count(b => b.Value && vote.Voters.Contains(b.Key));
            anyNo = vote.Ballots.Any(b => !b.Value && vote.Voters.Contains(b.Key));
            needed = vote.Voters.Count;
        }
        if (anyNo)
        {
            End(vote, "someone voted no");
            return;
        }
        if (needed < MinVoters)
        {
            End(vote, "not enough players left");
            return;
        }
        if (yes >= needed)
        {
            if (!Remove(vote)) return;
            Kick(game, vote);
            return;
        }
        var seconds = Math.Max(0, (int)Math.Ceiling((vote.Ends - DateTime.UtcNow).TotalSeconds));
        foreach (var p in AudienceOf(game, vote))
        {
            var id = p.UserIdentification.mAccountId;
            // The target sees the vote too (3: theirs, no ballot); the other team doesn't see it.
            int mine;
            lock (Lock) mine = id == vote.Target ? 3 : vote.Ballots.TryGetValue(id, out var b) ? (b ? 1 : 2) : 0;
            Send(p, $"vote\t{vote.TargetName}\t{vote.StarterName}\t{yes}\t{needed}\t{seconds}\t{mine}");
        }
    }

    private static void Kick(ServerGame game, Vote vote)
    {
        var gameId = vote.GameId;
        Logger.Warn($"game {gameId}: the players voted {vote.TargetName} out");
        foreach (var p in game.ServerPlayers.Values)
            Send(p, $"passed\t{vote.TargetName}");
        bool relay = false;
        if (game.ReplicatedGamePlayers.TryGetValue(vote.Target, out var entry))
        {
            var slot = entry.mSlotId;
            relay = Dedicated.KickByVote(gameId, slot);
            if (!relay && GameServerCommunicator.Link is NodeLinkProvider nodes && Guid.TryParse(game.ReplicatedGameData.mUUID, out var uuid))
            {
                _ = nodes.Server.Kick(uuid, slot);
                relay = true;
            }
        }
        // The relay's PlayerLeaving removes them from the Blaze game; if it doesn't (not on the
        // relay yet, or the relay is gone), do it here.
        _ = Task.Run(async () =>
        {
            if (relay) await Task.Delay(RelayGrace);
            if (ServerManager.GetServerGame(gameId) is not { } g ||
                !g.ServerPlayers.TryGetValue(vote.Target, out var target)) return;
            Logger.Info($"game {gameId}: removing {vote.TargetName} from the Blaze game (vote kick)");
            g.RemoveGameParticipant(target, PlayerRemovedReason.PLAYER_KICKED);
        });
    }

    private static uint _nextId = 0x40000000;

    private static void Send(ServerPlayer to, string text)
    {
        var message = new ChatServerMessage
        {
            mMessageId = Interlocked.Increment(ref _nextId),
            mPayload = new ChatClientMessage
            {
                mType = VoteType,
                mAttrMap = new SortedDictionary<uint, string> { [MessagingComponent.TextAttribute] = text },
                mTargetIds = new List<ulong>()
            },
            mSource = new BlazeObjectId(0, 0x7802, 1),
            mSourceName = "RinkSide",
            mTimestamp = (uint)DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        };
        _ = to.BlazeServerConnection.NotifyAsync(MessagingComponentBase.Id, (ushort)Notification.NotifyMessage, message, false);
    }
}
