using Blaze3SDK;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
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
        if (packet.Frame.Component == GameManagerBase.Id && packet.Frame.Command == UserSetGameListCommand &&
            packet.Frame.MsgType == FireFrame.MessageType.MESSAGE)
            return UserSetGameListAsync(connection, packet);
        return base.OnProtoFirePacketReceivedAsync(connection, packet);
    }

    // GameManager getUserSetGameListSubscription (a lobby room's games): the SDK declares no
    // response for it, but the game wants a GetGameListResponse, so it is answered here.
    private const ushort UserSetGameListCommand = (ushort)GameManagerBase.GameManagerCommand.getUserSetGameListSubscription;

    private async Task UserSetGameListAsync(ProtoFireConnection connection, ProtoFirePacket packet)
    {
        var request = packet.Decode(typeof(GetUserSetGameListSubscriptionRequest), Configuration.Decoder);
        var player = ServerManager.GetServerPlayerByConnectionId(connection.ID);
        IBlazePacket response = player == null
            ? request.CreateResponsePacket(new NullStruct(), (int)Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED)
            : request.CreateResponsePacket(Components.Blaze.GameManager.SubscribeUserSet(player,
                (GetUserSetGameListSubscriptionRequest)request.DataObj));
        await connection.SendAsync(response.ToProtoFirePacket(Configuration.Encoder)).ConfigureAwait(false);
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