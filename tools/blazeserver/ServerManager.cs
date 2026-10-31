using System.Collections.Concurrent;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using NLog;

namespace Zamboni3;

public static class ServerManager
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly ConcurrentDictionary<long, ServerPlayer> ServerPlayers = new();
    private static readonly ConcurrentDictionary<long, QueuedPlayer> QueuedPlayers = new();
    private static readonly ConcurrentDictionary<ulong, ServerGame> ServerGames = new();

    public static void AddServerPlayer(long userId, ServerPlayer serverPlayer)
    {
        // Logging in again (a restarted game) while the old session is still
        // here: drop it completely, or its queue entry and game membership
        // linger on a dead connection and pair others with a ghost.
        var existing = GetServerPlayerByName(serverPlayer.UserIdentification.mName) ?? GetServerPlayerByUserId(userId);
        if (existing != null)
        {
            Logger.Info($"{existing.UserIdentification.mName}: logged in again, old session dropped");
            ForgetPlayer(existing, PlayerRemovedReason.BLAZESERVER_CONN_LOST);
        }
        ServerPlayers[userId] = serverPlayer;

        UserSessionsBase.Server.NotifyUserAuthenticated(serverPlayer.BlazeServerConnection, new NotifyUserAuthenticated
        {
            mSUBS = true,
            mBlazeUserId = serverPlayer.UserIdentification.mAccountId
        },true);

        UserSessionsBase.Server.NotifyUserAddedAsync(serverPlayer.BlazeServerConnection, new NotifyUserAdded
        {
            mUserInfo = serverPlayer.UserIdentification
        },true);
        
        UserSessionsBase.Server.NotifyUserSessionExtendedDataUpdateAsync(serverPlayer.BlazeServerConnection, new UserSessionExtendedDataUpdate()
        {
            mExtendedData = new UserSessionExtendedData(),
            mUserId =  serverPlayer.UserIdentification.mAccountId
        },true);

        // EA SPORTS Hockey League: the player's club into the session.
        Components.Blaze.ClubsComponent.PlayerLoggedIn(serverPlayer);
    }

    public static void AddQueuedPlayer(long userId, QueuedPlayer queuedPlayer)
    {
        QueuedPlayers[userId] = queuedPlayer;  // a new search replaces an old one
    }

    // A player whose session ends (disconnect, or a new login): out of the
    // player list, the matchmaking queue and any game.
    public static void ForgetPlayer(ServerPlayer player, PlayerRemovedReason reason)
    {
        var id = player.UserIdentification.mAccountId;
        if (ServerPlayers.TryGetValue(id, out var current) && ReferenceEquals(current, player))
        {
            ServerPlayers.TryRemove(id, out _);
            Clubs.OnlineClub.TryRemove(player.UserIdentification.mBlazeId, out _);
        }
        if (QueuedPlayers.TryGetValue(id, out var queued) && ReferenceEquals(queued.ServerPlayer, player))
            QueuedPlayers.TryRemove(id, out _);
        GetServerGame(player)?.RemoveGameParticipant(player, reason);
        Components.Blaze.PlaygroupsComponent.PlayerLeft(player);
        Components.Blaze.RoomsComponent.PlayerLeft(player);
        Components.Blaze.GameManager.PlayerLeft(player);
    }

    public static bool IsConnected(ServerPlayer player)
    {
        try
        {
            return player.BlazeServerConnection.ProtoFireConnection.Socket.Connected;
        }
        catch (ObjectDisposedException)
        {
            return false;
        }
    }

    public static void AddServerGame(ulong gameId, ServerGame serverGame)
    {
        ServerGames.TryAdd(gameId, serverGame);
    }

    public static bool RemoveServerPlayerByUserId(long userId)
    {
        return ServerPlayers.TryRemove(userId, out _);
    }

    public static bool RemoveQueuedPlayerByUserId(long userId)
    {
        return QueuedPlayers.TryRemove(userId, out _);
    }

    public static bool RemoveServerGame(ulong gameId)
    {
        return ServerGames.TryRemove(gameId, out _);
    }

    public static ConcurrentDictionary<long, ServerPlayer> GetServerPlayers()
    {
        return ServerPlayers;
    }

    public static ConcurrentDictionary<long, QueuedPlayer> GetQueuedPlayers()
    {
        return QueuedPlayers;
    }

    public static ConcurrentDictionary<ulong, ServerGame> GetServerGames()
    {
        return ServerGames;
    }

    public static ServerPlayer? GetServerPlayerByConnectionId(long connectionId)
    {
        return ServerPlayers.Values.FirstOrDefault(serverPlayer => serverPlayer.BlazeServerConnection.ProtoFireConnection.ID == connectionId);
    }
    
    public static ServerPlayer? GetServerPlayerByUserId(long userId)
    {
        return ServerPlayers.GetValueOrDefault(userId);
    }

    public static ServerPlayer? GetServerPlayerByName(string name)
    {
        return ServerPlayers.Values.FirstOrDefault(p => p.UserIdentification.mName.Equals(name, StringComparison.OrdinalIgnoreCase));
    }

    public static ServerGame? GetServerGame(ulong gameId)
    {
        return ServerGames.GetValueOrDefault(gameId);
    }

    public static ServerGame? GetServerGame(ServerPlayer serverPlayer)
    {
        return ServerGames.Values.FirstOrDefault(serverGame => serverGame.ServerPlayers.Values.Contains(serverPlayer));
    }

    public static QueuedPlayer? GetQueuedPlayer(ServerPlayer serverPlayer)
    {
        return QueuedPlayers.Values.FirstOrDefault(queuedPlayer => queuedPlayer.ServerPlayer.Equals(serverPlayer));
    }
}