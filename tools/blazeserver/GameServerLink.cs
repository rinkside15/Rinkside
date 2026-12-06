#nullable enable
using Blaze3SDK.Blaze.GameManager;
using NLog;
using ZProtocol;

namespace Zamboni3;

// How Blaze drives game servers (documentation/servers/orchestrator-design.md section 10): ZProtocol to
// ZamboniGameServerProvider (GameServerCommunicator, the default) or the node link.
public interface IGameServerLink
{
    Task<ReserveInstanceResponse?> ReserveInstance(ServerPlayer creator, ReserveInstanceCommand command);
    Task DestroyInstance(ServerGame game);
    Task ResetAllInstances(string[] gameProtocolVersions);
    Task<ResponsePacket> InformPlayerJoining(ServerGame game, ServerPlayer player);
}

public enum ProviderLinkMode { ZProtocol, NodeLink }

// What game servers report, from either link or the in-process provider.
public static class GameServerEvents
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    private static ServerGame? Game(Guid uuid) => ServerManager.GetServerGames().Values.FirstOrDefault(g =>
        Guid.TryParse(g.ReplicatedGameData.mUUID, out var id) && id == uuid);

    // The server saw the player in this slot leave. False when the game or player is unknown.
    public static bool PlayerLeaving(Guid uuid, byte slot)
    {
        var game = Game(uuid);
        if (game == null) return false;
        var playerId = game.ReplicatedGamePlayers.Values.ToList().FirstOrDefault(player => player.mSlotId == slot).mPlayerId;
        var serverPlayer = ServerManager.GetServerPlayerByUserId(playerId);
        if (serverPlayer == null) return false;
        game.RemoveGameParticipant(serverPlayer, PlayerRemovedReason.PLAYER_LEFT);
        return true;
    }

    // Play began in a dedicated game (puck drop): forfeits are timed from it.
    public static void PlayStarted(Guid uuid)
    {
        var game = Game(uuid);
        if (game == null) return;
        game.MatchStartedAt ??= DateTime.UtcNow;
        Logger.Info($"game {game.ReplicatedGameData.mGameId}: play started");
    }

    // An observer's relay hello, from a node (the in-process relays raise ObserverStream.Hello).
    public static void ObserverHello(Guid uuid, string name, string ip)
    {
        if (Game(uuid) is { } game && System.Net.IPAddress.TryParse(ip, out var address))
            Observers.NoteHello(game.ReplicatedGameData.mGameId, name, address);
    }

    // The game's relay, or the host it ran on, failed (plan 7.6 rule 1): void, no forfeit.
    public static void ServerFailure(Guid uuid, string why)
    {
        var gameId = Game(uuid)?.ReplicatedGameData.mGameId.ToString() ?? "(gone)";
        Logger.Warn($"game {gameId} ({uuid}): server failure, {why}: void, no forfeit, no rating change");
        ResultForwarder.ServerFailure(uuid);
    }
}

// The node link (ProviderLink: NodeLink): game hosts dial in on NodeLinkPort.
public sealed class NodeLinkProvider : IGameServerLink
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public readonly NodeLinkServer Server;

    public NodeLinkProvider(string keysFile)
    {
        Server = new NodeLinkServer(NodeLinkServer.ParseKeys(File.ReadAllLines(keysFile)))
        {
            PlayerLeaving = (uuid, slot) => GameServerEvents.PlayerLeaving(uuid, slot),
            PlayStarted = GameServerEvents.PlayStarted,
            ObserverHello = GameServerEvents.ObserverHello,
            ServerFailure = GameServerEvents.ServerFailure,
            Log = message => Logger.Info(message)
        };
    }

    public async Task<ReserveInstanceResponse?> ReserveInstance(ServerPlayer creator, ReserveInstanceCommand command)
    {
        var r = command.Request;
        var topology = r.Topology == ZamboniTopology.Dedicated ? "dedicated" : "relayed";
        var (status, host, port) = await Server.Reserve(creator.ExtendedData.mBestPingSiteAlias, r.GameId, r.Guid, topology,
                                                        r.GameProtocolVersion, r.MaxPlayers);
        if (status == "ok") return new ReserveInstanceResponse(new GameInstanceInfo(host, (ushort)port)) { Status = Status.Ok };
        Logger.Warn($"game {r.GameId}: no node took it ({status})");
        return null;
    }

    public Task DestroyInstance(ServerGame game) => Server.Destroy(Guid.Parse(game.ReplicatedGameData.mUUID));

    public Task ResetAllInstances(string[] gameProtocolVersions) => Server.Reset(gameProtocolVersions);

    public async Task<ResponsePacket> InformPlayerJoining(ServerGame game, ServerPlayer player)
    {
        var slot = game.ReplicatedGamePlayers[player.UserIdentification.mAccountId].mSlotId;
        var status = game.Instance == null
            ? "error"
            : await Server.Join(Guid.Parse(game.ReplicatedGameData.mUUID), slot, GameServerCommunicator.PlayerIp(player));
        return new GenericResponse { Status = status == "ok" ? Status.Ok : Status.Error };
    }
}
