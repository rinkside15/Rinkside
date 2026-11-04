using Blaze3SDK.Blaze.GameReporting;
using Blaze3SDK.Components;
using BlazeCommon;

namespace Zamboni3.Components.Blaze;

internal class GameReportingComponent : GameReportingComponentBase.Server
{
    private static readonly SemaphoreSlim ReportInsertLock = new(1, 1);

    public override async Task<NullStruct> SubmitGameReportAsync(SubmitGameReportRequest request, BlazeRpcContext context)
    {
        var reporterUserId = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)!.UserIdentification.mAccountId;

        // Noted before the report goes in: the EASHL stats count only these games.
        if (ServerManager.GetServerGame(request.mGameReport.mGameReportingId) is { } game && ResultForwarder.IsEashl(game))
        {
            Clubs.NoteEashlGame(request.mGameReport.mGameReportingId);
            if (request.mGameReport.mReport is ZamboniCommonComponents.Structs.TdfTagged.Report clubGame)
                Clubs.NoteGameReport(request.mGameReport.mGameReportingId, game.ReplicatedGameData.mUUID, clubGame);
        }

        if (Program.Database.isEnabled)
        {
            await ReportInsertLock.WaitAsync();
            try
            {
                await Program.Database.InsertReport(request, (ulong)reporterUserId);
            }
            finally
            {
                ReportInsertLock.Release();
            }
        }

        TelemetryForwarder.Reported(request.mGameReport.mGameReportingId, reporterUserId, request.mFinishedStatus.ToString());
        ResultForwarder.Add(request);
        // A HUT game's score, for its season record (SportsSeasonsComponent).
        if (request.mGameReport.mGameTypeName == "gameType6" &&
            request.mGameReport.mReport is ZamboniCommonComponents.Structs.TdfTagged.Report report && report.mPlayerReports != null)
            SportsSeasonsComponent.NoteScores(report.mPlayerReports.Select(p => ((long)p.Key, (int)p.Value.mSCOR)));

        NotifyResultNotificationAsync(context.BlazeConnection, new ResultNotification
        {
            mBlazeError = 0,
            mFinalResult = true,
            mGameHistoryId = request.mGameReport.mGameReportingId,
            mGameReportingId = request.mGameReport.mGameReportingId,
        }, true);

        return new NullStruct();
    }

    // A game against the CPU played while signed in sends its report here: nothing to
    // record (the leaderboard is online games), but it must not fail.
    public override Task<NullStruct> SubmitOfflineGameReportAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }
}
