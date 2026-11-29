using System.Net;
using System.Net.Sockets;
using Blaze3SDK.Blaze.GameManager;
using NLog;
using ZamboniGameServerProvider;
using ZProtocol;
using Protocol = ZProtocol.ZProtocol;

namespace Zamboni3;

public class GameServerCommunicator : IGameServerLink
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // The link games are placed through (ProviderLink): this one unless it is NodeLink.
    public static IGameServerLink Link { get; set; } = new GameServerCommunicator();

    // The provider's control address: one on this machine (its public address, which the
    // machine may not reach itself from inside a cloud network) is reached on loopback.
    private static string ControlIp(string ip)
    {
        return Program.ZamboniConfig.StartLocalGameServerProvider &&
               (ip == Program.GameServerIp || ip == Program.PublicIp) ? "127.0.0.1" : ip;
    }

    // The ping site's provider; an unknown site (no QoS result yet): the first one.
    private static GameServerProviderConfig Provider(string? pingSite)
    {
        var providers = Program.ZamboniConfig.GameServerProviders;
        return pingSite != null && providers.TryGetValue(pingSite, out var p) ? p : providers.Values.First();
    }

    private static bool IsProvider(IPAddress remoteIp)
    {
        return IPAddress.IsLoopback(remoteIp) && Program.ZamboniConfig.StartLocalGameServerProvider ||
               Program.ZamboniConfig.GameServerProviders.Values.Any(config => config.ResolveIp() == remoteIp.ToString());
    }

    public async Task<ReserveInstanceResponse> ReserveInstance(ServerPlayer creator, ReserveInstanceCommand command)
    {
        var target = Provider(creator.ExtendedData.mBestPingSiteAlias);
        var response = await GameServerProvider.SendAsync(ControlIp(target.ResolveIp()), target.ZProtocolPort, command);

        if (response is ReserveInstanceResponse r)
        {
            return r;
        }

        Logger.Debug("GameServerProvider might have blocked request");
        return null;
    }

    public async Task DestroyInstance(ServerGame serverGame)
    {
        var ipAddress = serverGame.Instance;
        ushort zProtocolPort = 3737;
        var gameServerProvider = Provider(serverGame.ReplicatedGameData.mPingSiteAlias);
        if (gameServerProvider != null) zProtocolPort = gameServerProvider.ZProtocolPort;

        if (ipAddress == null) return;

        var ip = Util.GetUIntAsIPAddress(ipAddress.Value.mIp);
        await GameServerProvider.SendAsync(ControlIp(ip), zProtocolPort, new DestroyInstanceCommand(Guid.Parse(serverGame.ReplicatedGameData.mUUID)));
    }

    public async Task ResetAllInstances(string[] gameVersionProtocols)
    {
        foreach (var gameServerProvider in Program.ZamboniConfig.GameServerProviders.Values)
        {
            await GameServerProvider.SendAsync(ControlIp(gameServerProvider.ResolveIp()), gameServerProvider.ZProtocolPort, new ResetAllInstancesCommand(gameVersionProtocols));
        }
    }

    public static string PlayerIp(ServerPlayer serverPlayer) =>
        ((IPEndPoint)serverPlayer.BlazeServerConnection.ProtoFireConnection.Socket.RemoteEndPoint)!.Address.ToString();

    public async Task<ResponsePacket> InformPlayerJoining(ServerGame serverGame, ServerPlayer serverPlayer)
    {
        var ipAddress = serverGame.Instance;
        ushort zProtocolPort = 3737;
        var gameServerProvider = Provider(serverGame.ReplicatedGameData.mPingSiteAlias);
        if (gameServerProvider != null) zProtocolPort = gameServerProvider.ZProtocolPort;

        if (ipAddress == null)
            return new GenericResponse
            {
                Status = Status.Error
            };

        var serverIp = Util.GetUIntAsIPAddress(ipAddress.Value.mIp);
        var playerIp = PlayerIp(serverPlayer);
        // No answer (provider down) counts as an error, not a crash.
        return await GameServerProvider.SendAsync(ControlIp(serverIp), zProtocolPort, new PlayerJoiningCommand(playerIp, serverGame.ReplicatedGamePlayers[serverPlayer.UserIdentification.mAccountId].mSlotId, Guid.Parse(serverGame.ReplicatedGameData.mUUID))) ?? new GenericResponse { Status = Status.Error };
    }

    public async Task Listen()
    {
        // Started without being awaited (Program): an error here is logged, never only a faulted
        // task, or relays' player-leaving callbacks stop with nothing said.
        var listener = new TcpListener(IPAddress.Any, Program.ZamboniConfig.CoreServerZProtocolPort);
        try
        {
            listener.Start();
        }
        catch (SocketException e)
        {
            Logger.Error($"game server callbacks off: port {Program.ZamboniConfig.CoreServerZProtocolPort} not open ({e.Message})");
            return;
        }

        while (true)
        {
            TcpClient client;
            try { client = await listener.AcceptTcpClientAsync(); }
            catch (SocketException e)
            {
                Logger.Warn($"game server callback not accepted: {e.Message}");
                continue;
            }

            _ = Task.Run(async () =>
            {
                using (client)
                {
                    var remoteIp = ((IPEndPoint)client.Client.RemoteEndPoint!).Address;

                    if (IsProvider(remoteIp))
                    {
                        try
                        {
                            await using var stream = client.GetStream();

                            var command = await Protocol.ReadCommandAsync(stream);

                            if (command == null)
                            {
                                Logger.Warn("Packet is null");
                                return;
                            }

                            if (command.Version != Protocol.ProtocolVersion)
                            {
                                Logger.Warn($"Version mismatch: {command.Version}");
                                return;
                            }

                            switch (command)
                            {
                                case PlayerLeavingCommand playerLeaving:
                                    var left = GameServerEvents.PlayerLeaving(playerLeaving.Guid, playerLeaving.Slot);
                                    await Protocol.SendResponseAsync(stream, new GenericResponse
                                    {
                                        Status = left ? Status.Ok : Status.Error
                                    });
                                    break;

                                default:
                                    Logger.Warn($"Unknown command type: {command.GetType().Name}");
                                    break;
                            }
                        }
                        catch (Exception ex)
                        {
                            Logger.Error(ex, "Error processing request");
                        }
                    }
                    else
                    {
                        Logger.Warn("Blocked packet from: " + remoteIp);
                    }
                }
            });
        }
    }
}