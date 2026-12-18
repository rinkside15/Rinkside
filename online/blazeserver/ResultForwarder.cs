#nullable enable
using System.Collections.Concurrent;
using System.Net.Http.Json;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Blaze.GameReporting;
using NLog;
using ZamboniCommonComponents.Structs.TdfTagged;

namespace Zamboni3;

// Hands finished games to the match server (online/matchserver: accounts, stats,
// ranked rating, leaderboard). Both players' games send a report at the end; each
// has a full line (gamertag, score, home) for at least its own player, so lines are
// merged per game and the result goes out once both players are named. Gamertags
// are the launcher's account names. Off unless MatchServerUrl and MatchServerKey are set.
public static class ResultForwarder
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly HttpClient Http = Slots.MatchServerHttp(TimeSpan.FromSeconds(10), Program.ZamboniConfig.Slot);
    private static readonly ConcurrentDictionary<ulong, Pending> Games = new();
    // Matches voided by a game server failure (GameServerEvents.ServerFailure).
    private static readonly ServerFailures Failures = new();

    // The match's relay or its host failed: no result or forfeit counts, and a forfeit
    // waiting to be decided is cancelled.
    public static void ServerFailure(Guid match) => Failures.Fail(match);

    public static bool Failed(string matchId) => Failures.Failed(matchId);

    // A game's reports, by its reporting id. Its match id and ranked flag come from the
    // game when the first report arrives: the game may be gone by the second (a second
    // match id would send the result twice).
    private class Pending
    {
        public readonly ReportLines Lines = new();
        public string MatchId = "";
        public bool Ranked;
        public bool Sent;
        // A report named a player who quit or dropped: no score from this game counts.
        public bool Interrupted;
        // Two reports disagree on a player's line: no result counts.
        public bool Disputed;
        // A forfeit was started for this game (by a leave the Blaze server saw, or a report).
        public bool Forfeiting;
        // Enforce: the opponent's report said this player quit (their own report may never come).
        public string? ForeignQuitter;
        public long ForeignQuitterId;
        public ServerGame? ForfeitGame;
        public ServerPlayer? ForfeitOpponent;
        public bool GraceStarted;
        // Players whose own game reported losing the link to the other (ReportLines.LostLink).
        public readonly HashSet<string> LostLink = new(StringComparer.OrdinalIgnoreCase);
        // Players another player's report flagged QUIT or DISC, whether or not the game still
        // existed (a host's drop ends it before the opponent's report comes).
        public readonly HashSet<string> FlaggedByOthers = new(StringComparer.OrdinalIgnoreCase);
        // Players whose own report came.
        public readonly HashSet<string> Reported = new(StringComparer.OrdinalIgnoreCase);
        public DateTime Seen = DateTime.UtcNow;
    }

    // Enforce: how long a result waits for the other player's own report before it is decided
    // without it (a player who closed the game or quit never sends it).
    private static readonly TimeSpan ReportGrace = TimeSpan.FromSeconds(30);

    // Hockey Ultimate Team's games (its report type): not head-to-head results.
    private const string UltimateTeamReport = "gameType6";

    // Sends the posts an earlier run left waiting.
    public static void Start()
    {
        var config = Program.ZamboniConfig;
        if (!string.IsNullOrEmpty(config.MatchServerUrl) && !string.IsNullOrEmpty(config.MatchServerKey)) Queue.Resume();
    }

    private static readonly ResultQueue Queue = new(Http, Program.ZamboniConfig.MatchServerUrl,
        Program.ZamboniConfig.MatchServerKey, Program.ZamboniConfig.ResultRetries, Program.ZamboniConfig.ResultQueuePath,
        message => Logger.Info(message), message => Logger.Warn(message));

    public static async Task Add(SubmitGameReportRequest request, long reporter)
    {
        var config = Program.ZamboniConfig;
        if (string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        if (request.mFinishedStatus != GameReportPlayerFinishedStatus.GAMEREPORT_FINISHED_STATUS_FINISHED) return;
        if (request.mGameReport.mReport is not Report report || report.mPlayerReports == null) return;

        if (request.mGameReport.mGameTypeName == UltimateTeamReport) return;
        var gameId = request.mGameReport.mGameReportingId;
        if (ServerManager.GetServerGame(gameId) is { } played && IsEashl(played)) return;

        // Who the result may name is the server's own roster of the game, by name as they signed
        // in: a report's ids and gamertags are its sender's word (one player could post a ranked
        // result against any account, from a lobby of their own).
        var roster = ReportTrust.Players(gameId);
        if (roster == null || !roster.Contains(reporter))
        {
            Logger.Info($"game {gameId}: result report from a player not in the game ignored");
            return;
        }
        var names = new Dictionary<ulong, string>();
        foreach (var id in report.mPlayerReports.Keys)
            if (roster.Contains((long)id) && await KnownUsers.FindAsync((long)id) is { mName: { Length: > 0 } name })
                names[id] = name;
        var lines = report.mPlayerReports.Where(l => names.ContainsKey(l.Key)).ToList();

        // A game that ended because a player quit or dropped (the game marks them QUIT/DISC):
        // its score is only the score when they left (a 0-0 draw 40 s in, counted as a real
        // result). The forfeit the Blaze server started when they left decides it
        // (ServerGame.RemoveParticipant: void in the first 30 s, else the leaver loses).
        // Each player's line counts from their own game's report (ReportTrust) under Log too:
        // one player's report must not decide a match.
        var trust = config.GameReportTrust;
        var enforce = trust != ReportTrustMode.Off;
        var flagged = lines.Where(line => line.Value.mDISC != 0 || line.Value.mQUIT != 0).ToList();
        var leaverIds = ReportLines.Leavers(lines.Select(l => (l.Key, flagged.Contains(l))), reporter, enforce).ToHashSet();
        var leavers = flagged.Where(line => leaverIds.Contains(line.Key)).Select(line => names[line.Key]).ToList();
        var foreignFlags = flagged.Where(line => (long)line.Key != reporter).ToList();

        var pending = Games.GetOrAdd(gameId, id => NewPending(id, ServerManager.GetServerGame(id)));
        object? payload;
        lock (pending)
        {
            if (ReportLines.LostLink(lines.Select(l => (l.Key, l.Value.mDISC != 0, l.Value.mQUIT != 0)), reporter) &&
                names.TryGetValue((ulong)reporter, out var own))
                pending.LostLink.Add(own);
            if (names.TryGetValue((ulong)reporter, out var reporterName)) pending.Reported.Add(reporterName);
            foreach (var line in foreignFlags) pending.FlaggedByOthers.Add(names[line.Key]);
            if (enforce && foreignFlags.Count > 0)
                Logger.Info($"game {gameId} ({Mode(pending)}): a quit flag on another player's line ignored");
            if (enforce && foreignFlags.Count == 1 && pending.ForeignQuitter == null &&
                ServerManager.GetServerGame(gameId) is { } flagGame)
            {
                pending.ForeignQuitter = names[foreignFlags[0].Key];
                pending.ForeignQuitterId = (long)foreignFlags[0].Key;
                pending.ForfeitGame = flagGame;
                pending.ForfeitOpponent = flagGame.ServerPlayers.GetValueOrDefault(reporter);
            }
            if (leavers.Count > 0 && !pending.Interrupted)
            {
                pending.Interrupted = true;
                Logger.Info($"game {gameId}: a player quit or dropped; the forfeit decides the result");
            }
            if (pending.Interrupted)
            {
                // A player who quits from the pause menu ends the match first (both games report
                // them QUIT) and only then leaves the game, when it is no longer in play: the
                // report starts their forfeit, or nothing would count.
                var game = ServerManager.GetServerGame(gameId);
                var quitter = leavers.Count == 1 ? leavers[0] : null;
                var opponent = game?.ServerPlayers.Values.FirstOrDefault(p =>
                    quitter != null && !string.Equals(p.UserIdentification.mName, quitter, StringComparison.OrdinalIgnoreCase) &&
                    names.ContainsKey((ulong)p.UserIdentification.mAccountId));
                if (game != null && quitter != null && opponent != null && !pending.Forfeiting)
                {
                    pending.Forfeiting = true;
                    var playedSeconds = game.PlayedSeconds() ?? game.LastPlayedSeconds ?? 0;
                    Logger.Info($"game {gameId}: {quitter} left {opponent.UserIdentification.mName} after {playedSeconds:0.0} s of play (report)");
                    StartForfeit(game, quitter, opponent, playedSeconds);
                }
                return;
            }
            foreach (var (id, line) in lines)
            {
                if (string.IsNullOrEmpty(line.mGTAG)) continue;  // a partial copy
                if (pending.Lines.Add(id, new ReportLines.Line(names[id], line.mSCOR, line.mHOME), (long)id == reporter, enforce) &&
                    enforce && !pending.Disputed)
                {
                    // Every copy of an honest match plays the same match: a player's own score
                    // that the other's copy contradicts is one player's word against the other's.
                    pending.Disputed = true;
                    Logger.Info($"game {gameId} ({Mode(pending)}): reports disagree on a player's line; no result counts");
                }
            }
            payload = Complete(gameId, pending);
            if (payload == null && enforce && !pending.Sent && !pending.GraceStarted)
            {
                pending.GraceStarted = true;
                _ = Grace(gameId, pending);
            }
        }
        foreach (var (key, old) in Games)
            if (DateTime.UtcNow - old.Seen > TimeSpan.FromHours(1)) Games.TryRemove(key, out _);
        if (payload != null) _ = Send(payload, pending.MatchId);
    }

    // The result once both players' lines are in (the caller holds the lock).
    private static object? Complete(ulong gameId, Pending pending)
    {
        if (pending.Sent || pending.Disputed || pending.Lines.Result() is not var (home, away)) return null;
        if (Failures.VoidResult(pending.MatchId, ref pending.Sent))
        {
            Logger.Info($"game {gameId} ({Mode(pending)}): reports ignored, the game server failed");
            return null;
        }
        pending.Sent = true;
        return new
        {
            match_id = pending.MatchId, mode = pending.Ranked ? "ranked_versus" : "versus",
            host = home.Name, guest = away.Name, host_score = home.Score, guest_score = away.Score
        };
    }

    // Log and Enforce: only one player's own report came. The other's never will when they quit
    // from the pause menu (the opponent's report said so: they forfeit) or closed the game after
    // the final whistle (the opponent's copy of their line counts). While that player is still in
    // the match nothing is decided: the report came early (sent mid-match, it would otherwise
    // count, or forfeit them, 30 s later), and their own comes when the match ends or they leave.
    private static async Task Grace(ulong gameId, Pending pending)
    {
        await Task.Delay(ReportGrace);
        for (var waits = 0; waits < MaxGraceWaits && StillPlaying(gameId, pending); waits++) await Task.Delay(ReportGrace);
        object? payload;
        lock (pending)
        {
            if (pending.Sent || pending.Disputed || pending.Interrupted || pending.Forfeiting) return;
            // The flagged player never left the game: no quit, whatever the report said.
            if (pending.ForeignQuitter != null && pending.ForfeitGame != null && pending.ForfeitOpponent != null &&
                !pending.ForfeitGame.ServerPlayers.ContainsKey(pending.ForeignQuitterId))
            {
                pending.Interrupted = pending.Forfeiting = true;
                var played = pending.ForfeitGame.PlayedSeconds() ?? pending.ForfeitGame.LastPlayedSeconds ?? 0;
                Logger.Info($"game {gameId} ({Mode(pending)}): the quitter's own report never came; forfeit from the opponent's report");
                StartForfeit(pending.ForfeitGame, pending.ForeignQuitter, pending.ForfeitOpponent, played);
                return;
            }
            pending.Lines.FillFromForeign();
            payload = Complete(gameId, pending);
            if (payload != null)
                Logger.Info($"game {gameId} ({Mode(pending)}): a player's own report never came; result counted from the opponent's copy");
        }
        if (payload != null) await Send(payload, pending.MatchId);
    }

    // An hour of ReportGrace: longer than any match.
    private const int MaxGraceWaits = 120;

    // The game is in play with a player in it whose own report has not come.
    private static bool StillPlaying(ulong gameId, Pending pending)
    {
        if (ServerManager.GetServerGame(gameId) is not { } game || game.ReplicatedGameData.mGameState != GameState.IN_GAME) return false;
        lock (pending) return !pending.Sent && game.ServerPlayers.Keys.Any(id => !pending.Lines.OwnLines.Contains((ulong)id));
    }

    private static string Mode(Pending pending) => pending.Ranked ? "ranked Versus" : "Versus";

    // A finished EASHL club game, for the website's club standings and recent club games.
    public static void ClubGame(string matchId, (uint Id, string Name, int Score, bool Home) home,
                                (uint Id, string Name, int Score, bool Home) away, bool overtime)
    {
        var config = Program.ZamboniConfig;
        if (string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        var payload = new
        {
            game_id = matchId,
            home = new { id = home.Id, name = home.Name, score = home.Score },
            away = new { id = away.Id, name = away.Name, score = away.Score },
            overtime
        };
        _ = Send(payload, matchId, "/api/server/club-game");
    }

    // How long a forfeit waits before it is decided: a crash or a network outage often
    // takes both players' games down within a second or two, and a player leaving right
    // after the final horn is still followed by the other game's end-of-match report.
    private static readonly TimeSpan ForfeitWait = TimeSpan.FromSeconds(30);

    // A player left (or dropped from) a game in progress. Decided after ForfeitWait: when
    // a report shows the game was finished, or the opponent's session ended too (both
    // games crashed or lost the server), nobody forfeits and the match is voided unless
    // the reports name its score. Otherwise the match server voids it within its
    // early-disconnect grace period, else the quitter loses; a result the games already
    // reported for this match stands.
    // Game ids restart with the server; the game's UUID keeps match ids unique.
    private static Pending NewPending(ulong id, ServerGame? game) => new()
    {
        MatchId = game != null ? game.ReplicatedGameData.mUUID : $"{id}-{DateTime.UtcNow:yyyyMMddHHmmss}",
        Ranked = game != null && IsRanked(game),
    };

    public static void Forfeit(ServerGame game, string quitter, ServerPlayer opponent, double elapsedSeconds)
    {
        if (IsUltimateTeam(game) || IsEashl(game)) return;
        var pending = Games.GetOrAdd(game.ReplicatedGameData.mGameId, id => NewPending(id, game));
        lock (pending)
        {
            if (pending.Forfeiting) return;  // a report already started it
            pending.Forfeiting = true;
        }
        StartForfeit(game, quitter, opponent, elapsedSeconds);
    }

    private static void StartForfeit(ServerGame game, string quitter, ServerPlayer opponent, double elapsedSeconds)
    {
        var config = Program.ZamboniConfig;
        if (string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        var opponentName = opponent.UserIdentification.mName;
        if (string.IsNullOrEmpty(quitter) || string.IsNullOrEmpty(opponentName)) return;
        if (IsUltimateTeam(game) || IsEashl(game)) return;
        var gameId = game.ReplicatedGameData.mGameId;
        var matchId = game.ReplicatedGameData.mUUID;
        var ranked = IsRanked(game);
        _ = DecideForfeit(gameId, matchId, ranked, quitter,
                          opponent, Math.Max(0, Math.Round(elapsedSeconds, 1)));
    }

    private static async Task DecideForfeit(ulong gameId, string matchId, bool ranked,
                                            string quitter, ServerPlayer opponent, double elapsed)
    {
        var opponentName = opponent.UserIdentification.mName;
        if (await Failures.CancelForfeit(matchId, ForfeitWait, () =>
            { if (Games.TryGetValue(gameId, out var voided)) lock (voided) voided.Sent = true; }))
        {
            Logger.Info($"{quitter} left {opponentName}'s game {gameId}: no forfeit, the game server failed");
            return;
        }
        string? noForfeit = null;
        if (Games.TryGetValue(gameId, out var pending))
        {
            lock (pending)
            {
                if (pending.Sent) return;  // both reports came in: that result counts
                pending.Sent = true;       // a late second report must not count it again
                // A report that only says the player left is no finished game: the opponent's
                // report flagging the quitter, whose own report never came, is not one either
                // (2026-12-02: a host's drop ended the game before his opponent's report came).
                var flaggedLeft = pending.FlaggedByOthers.Contains(quitter) && !pending.Reported.Contains(quitter);
                if (!pending.Interrupted && pending.Lines.Players.Count > 0 && !flaggedLeft) noForfeit = "the game had finished";
                // The "quitter's" own game says the opponent dropped: the link went down for both
                // games at once and the other game only told the server first (the host's, as a
                // rule, so its opponent always lost).
                else if (pending.LostLink.Contains(quitter)) noForfeit = "both games lost the link";
            }
        }
        if (noForfeit == null &&
            (!ReferenceEquals(ServerManager.GetServerPlayerByUserId(opponent.UserIdentification.mAccountId), opponent) ||
             !ServerManager.IsConnected(opponent)))
        {
            noForfeit = "both players dropped";
        }
        if (noForfeit != null) Logger.Info($"{quitter} left {opponentName}'s game {gameId}: no forfeit, {noForfeit}");
        var payload = new
        {
            match_id = matchId, mode = ranked ? "ranked_versus" : "versus",
            quitter, opponent = opponentName, elapsed, no_forfeit = noForfeit != null
        };
        await Send(payload, matchId, "/api/server/forfeit");
    }

    // An EA SPORTS Hockey League game (a Drop-In or a club game): its matchmaking sets
    // ClubRules, which Online Team Play leaves "abstain". Not a head-to-head result.
    public static bool IsEashl(ServerGame game) =>
        game.ReplicatedGameData.mGameAttribs != null &&
        game.ReplicatedGameData.mGameAttribs.TryGetValue("ClubRules", out var rules) &&
        !string.IsNullOrEmpty(rules) && rules != "abstain";

    // Only Online Versus (OSDK game mode 1) is rated: Team Play, shootouts and the rest are
    // unranked whatever the game's Ranked flag says. And only a game matchmaking made (Ranked
    // Quick Match searches): the Ranked setting of a createGame is its creator's own choice, so
    // anyone could otherwise host a "ranked" game for a friend to lose.
    public static bool IsRanked(ServerGame game) =>
        game.Matchmade &&
        game.ReplicatedGameData.mGameSettings.HasFlag(GameSettings.Ranked) &&
        game.ReplicatedGameData.mGameAttribs != null &&
        game.ReplicatedGameData.mGameAttribs.TryGetValue("OSDK_gameMode", out var mode) && mode == "1";

    // A Hockey Ultimate Team game (OSDK game mode 6).
    public static bool IsUltimateTeam(ServerGame game) =>
        game.ReplicatedGameData.mGameAttribs != null &&
        game.ReplicatedGameData.mGameAttribs.TryGetValue("OSDK_gameMode", out var mode) && mode == "6";

    // Whether two games reach each other directly faster than through the server: the match
    // server's tunnel has them ping each other (/api/server/peer-probe). Direct is the slower
    // side's round trip (-1: no answer), Server each one's round trip to the tunnel (-1: not
    // known); null when the probe could not run (Why says why).
    public record PeerProbeResult(bool Ok, int Direct, int ServerA, int ServerB, string Why);

    public static async Task<PeerProbeResult> PeerProbe(ulong xuidA, ulong xuidB)
    {
        var config = Program.ZamboniConfig;
        try
        {
            using var message = new HttpRequestMessage(HttpMethod.Post, $"{config.MatchServerUrl.TrimEnd('/')}/api/server/peer-probe");
            message.Headers.Add("X-Server-Key", config.MatchServerKey);
            message.Content = JsonContent.Create(new { a = xuidA, b = xuidB });
            var response = await Http.SendAsync(message);
            if (!response.IsSuccessStatusCode) return new PeerProbeResult(false, -1, -1, -1, $"HTTP {(int)response.StatusCode}");
            var body = await response.Content.ReadFromJsonAsync<System.Text.Json.JsonElement>();
            if (!body.TryGetProperty("ok", out var ok) || !ok.GetBoolean())
                return new PeerProbeResult(false, -1, -1, -1,
                    body.TryGetProperty("why", out var why) ? why.GetString() ?? "" : "no answer");
            var server = body.GetProperty("server_ms");
            return new PeerProbeResult(true, body.GetProperty("direct_ms").GetInt32(), server[0].GetInt32(), server[1].GetInt32(), "");
        }
        catch (Exception e)
        {
            return new PeerProbeResult(false, -1, -1, -1, e.Message);
        }
    }

    // The account behind a sign-in: the match server knows which accounts' games are
    // online through its game tunnel with a valid game ticket (/api/server/verify).
    // Null when not verified (or the match server is unreachable).
    public static async Task<string?> VerifiedName(ulong xuid, string ip)
    {
        var config = Program.ZamboniConfig;
        var url = $"{config.MatchServerUrl.TrimEnd('/')}/api/server/verify?xuid={xuid}&ip={Uri.EscapeDataString(ip)}";
        // The game registers with the tunnel as it starts; give a sign-in right after a moment.
        for (var attempt = 0; attempt < 4; ++attempt)
        {
            try
            {
                using var message = new HttpRequestMessage(HttpMethod.Get, url);
                message.Headers.Add("X-Server-Key", config.MatchServerKey);
                var response = await Http.SendAsync(message);
                if (response.IsSuccessStatusCode)
                {
                    var body = await response.Content.ReadFromJsonAsync<System.Text.Json.JsonElement>();
                    if (body.TryGetProperty("verified", out var v) && v.GetBoolean())
                        return body.GetProperty("username").GetString();
                }
            }
            catch (Exception e)
            {
                Logger.Warn($"sign-in check failed: {e.Message}");
            }
            await Task.Delay(1000);
        }
        return null;
    }

    // The account name a XUID belongs to (/api/server/name; XUIDs are derived from names), for a
    // player the server has not seen sign in. Null when there is none or the match server is
    // unreachable; one try with a short wait, as a lookup waits for it.
    public static async Task<string?> AccountName(ulong xuid)
    {
        var config = Program.ZamboniConfig;
        if (string.IsNullOrEmpty(config.MatchServerUrl)) return null;
        try
        {
            using var message = new HttpRequestMessage(HttpMethod.Get, $"{config.MatchServerUrl.TrimEnd('/')}/api/server/name?xuid={xuid}");
            message.Headers.Add("X-Server-Key", config.MatchServerKey);
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(3));
            var response = await Http.SendAsync(message, timeout.Token);
            if (!response.IsSuccessStatusCode) return null;
            var body = await response.Content.ReadFromJsonAsync<System.Text.Json.JsonElement>(cancellationToken: timeout.Token);
            return body.TryGetProperty("username", out var name) && name.ValueKind == System.Text.Json.JsonValueKind.String
                ? name.GetString() : null;
        }
        catch (Exception e)
        {
            Logger.Warn($"account name for {xuid:X16}: {e.Message}");
            return null;
        }
    }

    // Keyed by the match UUID: the match server counts a retried post once.
    private static Task Send(object payload, string matchId, string path = "/api/server/results") =>
        Queue.Post(path, matchId, System.Text.Json.JsonSerializer.Serialize(payload));
}
