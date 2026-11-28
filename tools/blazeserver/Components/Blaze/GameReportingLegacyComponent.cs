using Blaze3SDK.Blaze.GameReportingLegacy;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;

namespace Zamboni3.Components.Blaze;

internal class GameReportingLegacyComponent : GameReportingLegacyComponentBase.Server
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly SemaphoreSlim ReportInsertLock = new(1, 1);

    public override async Task<NullStruct> SubmitGameReportAsync(GameReport request, BlazeRpcContext context)
    {
        var reporter = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)!;
        var reporterUserId = reporter.UserIdentification.mAccountId;
        var trust = Program.ZamboniConfig.GameReportTrust;
        var gameId = request.mGameReportingId;
        var game = ServerManager.GetServerGame(gameId);
        // Security fix 4 (ReportTrust), as in GameReportingComponent: a game the server does not
        // know is dropped in Log too. An observer's report is never stored; it gets a player's answer.
        var inGame = trust == ReportTrustMode.Off ? true : ReportTrust.IsParticipant(gameId, game?.ServerPlayers.Keys, reporterUserId);
        var participant = reporter.Observer == null && inGame == true;
        if (inGame == null)
            Logger.Info($"game {gameId} (legacy): report for a game the server does not know dropped");
        else if (!participant)
            Logger.Info($"game {gameId} ({ReportTrust.ModeName($"gameType{request.mGameTypeId}", false)}, legacy): report " +
                        "from a player not in the game " + (trust == ReportTrustMode.Enforce ? "dropped" : "(Enforce would drop it)"));
        if (trust == ReportTrustMode.Enforce && request.mPlayerReportMap != null)
            request.mPlayerReportMap = new(request.mPlayerReportMap.Where(p => p.Key == reporterUserId)
                .ToDictionary(p => p.Key, p => p.Value));

        if (Program.Database.isEnabled && reporter.Observer == null && inGame != null && (participant || trust != ReportTrustMode.Enforce))
        {
            await ReportInsertLock.WaitAsync();
            try
            {
                await Program.Database.InsertLegacyReport(request, reporterUserId);
            }
            finally
            {
                ReportInsertLock.Release();
            }
        }

        NotifyResultNotificationAsync(context.BlazeConnection, new ResultNotification
        {
            mBlazeError = 0,
            mFinalResult = true,
            mGameReportingId = request.mGameReportingId
        }, true);
        return new NullStruct();
    }
}