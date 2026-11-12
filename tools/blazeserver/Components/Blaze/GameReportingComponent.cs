using Blaze3SDK;
using Blaze3SDK.Blaze.GameReporting;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;

namespace Zamboni3.Components.Blaze;

internal class GameReportingComponent : GameReportingComponentBase.Server
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly SemaphoreSlim ReportInsertLock = new(1, 1);

    public override async Task<NullStruct> SubmitGameReportAsync(SubmitGameReportRequest request, BlazeRpcContext context)
    {
        // A report can arrive after its sender's player is gone (disconnected).
        var reporter = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID) ??
                       throw new BlazeRpcException(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);
        var reporterUserId = reporter.UserIdentification.mAccountId;
        var trust = Program.ZamboniConfig.GameReportTrust;
        // An observer gets a player's answer; its report is neither stored, forwarded nor counted.
        if (reporter.Observer != null || !FromParticipant(request, reporterUserId, trust))
        {
            NotifyResult(context, request.mGameReport.mGameReportingId);
            return new NullStruct();
        }

        // Noted before the report goes in: the EASHL stats count only these games.
        if (ServerManager.GetServerGame(request.mGameReport.mGameReportingId) is { } game && ResultForwarder.IsEashl(game))
        {
            Clubs.NoteEashlGame(request.mGameReport.mGameReportingId);
            if (request.mGameReport.mReport is ZamboniCommonComponents.Structs.TdfTagged.Report clubGame)
                Clubs.NoteGameReport(request.mGameReport.mGameReportingId, game.ReplicatedGameData.mUUID, clubGame, reporterUserId);
        }

        if (Program.Database.isEnabled)
        {
            await ReportInsertLock.WaitAsync();
            try
            {
                await Program.Database.InsertReport(trust == ReportTrustMode.Enforce ? OwnLineOnly(request, reporterUserId) : request,
                    (ulong)reporterUserId);
            }
            finally
            {
                ReportInsertLock.Release();
            }
        }

        TelemetryForwarder.Reported(request.mGameReport.mGameReportingId, reporterUserId, request.mFinishedStatus.ToString(),
            request.mGameReport.mReport is ZamboniCommonComponents.Structs.TdfTagged.Report { mPlayerReports: { } lines }
                ? ReportLines.Side(lines.Select(l => (l.Key, l.Value.mHOME)), reporterUserId) : null);
        ResultForwarder.Add(request, reporterUserId);
        // A HUT game's score, for its season record (SportsSeasonsComponent).
        if (request.mGameReport.mGameTypeName == "gameType6" &&
            request.mGameReport.mReport is ZamboniCommonComponents.Structs.TdfTagged.Report report && report.mPlayerReports != null)
            SportsSeasonsComponent.NoteScores(report.mPlayerReports.Select(p => ((long)p.Key, (int)p.Value.mSCOR)),
                trust == ReportTrustMode.Enforce ? reporterUserId : null);

        NotifyResult(context, request.mGameReport.mGameReportingId);
        return new NullStruct();
    }

    private void NotifyResult(BlazeRpcContext context, ulong gameReportingId) =>
        NotifyResultNotificationAsync(context.BlazeConnection, new ResultNotification
        {
            mBlazeError = 0,
            mFinalResult = true,
            mGameHistoryId = gameReportingId,
            mGameReportingId = gameReportingId,
        }, true);

    // Security fix 4 (ReportTrust): anyone signed in can send a report for any game id. A game
    // gone before any report of it cannot be checked, so its reports count.
    private static bool FromParticipant(SubmitGameReportRequest request, long reporter, ReportTrustMode trust)
    {
        if (trust == ReportTrustMode.Off) return true;
        var gameId = request.mGameReport.mGameReportingId;
        var game = ServerManager.GetServerGame(gameId);
        if (ReportTrust.IsParticipant(gameId, game?.ServerPlayers.Keys, reporter) != false) return true;
        var mode = ReportTrust.ModeName(request.mGameReport.mGameTypeName, game != null && ResultForwarder.IsEashl(game));
        Logger.Info($"game {gameId} ({mode}): report from a player not in the game " +
                    (trust == ReportTrustMode.Enforce ? "dropped" : "(Enforce would drop it)"));
        return trust != ReportTrustMode.Enforce;
    }

    // The report with only the reporter's own line: every game reports every player's line.
    private static SubmitGameReportRequest OwnLineOnly(SubmitGameReportRequest request, long reporter)
    {
        if (request.mGameReport.mReport is not ZamboniCommonComponents.Structs.TdfTagged.Report report ||
            report.mPlayerReports == null) return request;
        report.mPlayerReports = new(report.mPlayerReports.Where(p => (long)p.Key == reporter)
            .ToDictionary(p => p.Key, p => p.Value));
        var gameReport = request.mGameReport;
        gameReport.mReport = report;
        request.mGameReport = gameReport;
        return request;
    }

    // A game against the CPU played while signed in sends its report here: nothing to
    // record (the leaderboard is online games), but it must not fail.
    public override Task<NullStruct> SubmitOfflineGameReportAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }
}
