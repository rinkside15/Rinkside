using Blaze3SDK;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;

namespace Zamboni3;

public class ZamboniCoreServer(BlazeServerConfiguration settings) : BlazeServer(settings)
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // joinGame and the lobby's packets (Rooms, and the game browser its rooms list their games
    // with) at Debug, without their bodies: they were dumped whole in hex at Info, before any
    // sign-in, so anyone could fill the disk, and room passwords landed in the log.
    public override Task OnProtoFirePacketReceivedAsync(ProtoFireConnection connection, ProtoFirePacket packet)
    {
        if ((packet.Frame.Component == 0x0004 && packet.Frame.Command is 9 or 100 or 101 or 102) || packet.Frame.Component == 0x0015)
            Logger.Debug($"{connection.ID}: {packet.Frame.Component:X}/{packet.Frame.Command} {packet.Data.Length} bytes");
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