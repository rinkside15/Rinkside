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

        ResultForwarder.Add(request);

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
