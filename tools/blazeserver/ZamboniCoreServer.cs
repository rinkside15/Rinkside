using Blaze3SDK.Blaze.GameManager;
using BlazeCommon;
using NLog;

namespace Zamboni3;

public class ZamboniCoreServer(BlazeServerConfiguration settings) : BlazeServer(settings)
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public override Task OnProtoFireDisconnectAsync(ProtoFireConnection connection)
    {
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(connection.ID);
        if (serverPlayer == null) return base.OnProtoFireDisconnectAsync(connection);
        Logger.Info($"{serverPlayer.UserIdentification.mName}: disconnected");
        ServerManager.ForgetPlayer(serverPlayer, PlayerRemovedReason.BLAZESERVER_CONN_LOST);
        return base.OnProtoFireDisconnectAsync(connection);
    }
}