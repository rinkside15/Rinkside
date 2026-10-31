using Blaze3SDK.Blaze.GameManager;
using BlazeCommon;
using NLog;

namespace Zamboni3;

public class ZamboniCoreServer(BlazeServerConfiguration settings) : BlazeServer(settings)
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // GameManager::joinGame arrives raw here too (hex in the log), to see every
    // field the client sends, including any this SDK's request type lacks.
    public override Task OnProtoFirePacketReceivedAsync(ProtoFireConnection connection, ProtoFirePacket packet)
    {
        if (packet.Frame.Component == 0x0004 && packet.Frame.Command == 0x0009)
            Logger.Info($"{connection.ID}: joinGame raw {Convert.ToHexString(packet.Data)}");
        // The lobby (Rooms, and the game browser its rooms list their games with): raw too.
        if (packet.Frame.Component == 0x0015 ||
            (packet.Frame.Component == 0x0004 && packet.Frame.Command is 100 or 101 or 102))
            Logger.Info($"{connection.ID}: {packet.Frame.Component:X}/{packet.Frame.Command} raw {Convert.ToHexString(packet.Data)}");
        return base.OnProtoFirePacketReceivedAsync(connection, packet);
    }

    public override Task OnProtoFireDisconnectAsync(ProtoFireConnection connection)
    {
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(connection.ID);
        if (serverPlayer == null) return base.OnProtoFireDisconnectAsync(connection);
        Logger.Info($"{serverPlayer.UserIdentification.mName}: disconnected");
        ServerManager.ForgetPlayer(serverPlayer, PlayerRemovedReason.BLAZESERVER_CONN_LOST);
        return base.OnProtoFireDisconnectAsync(connection);
    }
}