using System.Collections.Concurrent;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;

namespace Zamboni3;

public static class ServerManager
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly ConcurrentDictionary<long, ServerPlayer> ServerPlayers = new();
    private static readonly ConcurrentDictionary<long, QueuedPlayer> QueuedPlayers = new();
    private static readonly ConcurrentDictionary<ulong, ServerGame> ServerGames = new();
    // Indexes of ServerPlayers by Blaze connection id and by name (names never change), changed
    // on every path that changes ServerPlayers. A lookup still checks the player is the one
    // ServerPlayers holds, so it never answers a player the list no longer has.
    private static readonly ConcurrentDictionary<long, ServerPlayer> ByConnection = new();
    private static readonly ConcurrentDictionary<string, ServerPlayer> ByName = new(StringComparer.OrdinalIgnoreCase);

    private static long ConnectionId(ServerPlayer player) => player.BlazeServerConnection.ProtoFireConnection.ID;

    private static void Index(ServerPlayer player)
    {
        ByConnection[ConnectionId(player)] = player;
        if (player.UserIdentification.mName is { } name) ByName[name] = player;
    }

    private static void Unindex(ServerPlayer player)
    {
        ByConnection.TryRemove(new KeyValuePair<long, ServerPlayer>(ConnectionId(player), player));
        if (player.UserIdentification.mName is { } name) ByName.TryRemove(new KeyValuePair<string, ServerPlayer>(name, player));
    }

    // The player ServerPlayers holds under its account id is this one.
    private static bool Listed(ServerPlayer player) =>
        ServerPlayers.TryGetValue(player.UserIdentification.mAccountId, out var current) && ReferenceEquals(current, player);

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
        // A different session left under this id (found by name above) is replaced: out of the indexes too.
        if (ServerPlayers.TryGetValue(userId, out var replaced) && !ReferenceEquals(replaced, serverPlayer)) Unindex(replaced);
        ServerPlayers[userId] = serverPlayer;
        Index(serverPlayer);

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
            Unindex(player);
            Clubs.OnlineClub.TryRemove(player.UserIdentification.mBlazeId, out _);
        }
        if (QueuedPlayers.TryGetValue(id, out var queued) && ReferenceEquals(queued.ServerPlayer, player))
            QueuedPlayers.TryRemove(id, out _);
        foreach (var game in GamesOf(player).ToList()) game.RemoveGameParticipant(player, reason);
        Observers.Leave(player);
        Observers.Forget(player);
        Components.Blaze.PlaygroupsComponent.PlayerLeft(player);
        Components.Blaze.RoomsComponent.PlayerLeft(player);
        Components.Blaze.GameManager.PlayerLeft(player);
    }

    // The games a player is in, in their session data (ULST, GameManager game objects 4/1), as
    // Blaze keeps it: a lobby room's player list shows who is in which game from it (and so
    // offers Join Session). Sent to the player, their room and their game.
    public static void SetUserGame(ServerPlayer player, ulong gameId, bool joined)
    {
        UserSessionExtendedData data;
        lock (player)  // two games changing at once must not drop each other's entry
        {
            data = player.ExtendedData;
            var list = (data.mBlazeObjectIdList ?? new List<Tdf.BlazeObjectId>())
                .Where(o => !(o.Type.Component == GameManagerBase.Id && o.Type.Type == 1 && (ulong)o.Id == gameId)).ToList();
            if (joined) list.Add(new Tdf.BlazeObjectId((long)gameId, GameManagerBase.Id, 1));
            data.mBlazeObjectIdList = list;
            player.ExtendedData = data;
        }
        var update = new UserSessionExtendedDataUpdate { mExtendedData = data, mUserId = player.UserIdentification.mBlazeId };
        var audience = Components.Blaze.RoomsComponent.PlayersOf(Components.Blaze.RoomsComponent.RoomIdOf(player))
            .Concat(GetServerGame(gameId)?.ServerPlayers.Values ?? Enumerable.Empty<ServerPlayer>())
            .Append(player).DistinctBy(p => p.UserIdentification.mAccountId);
        foreach (var to in audience)
            _ = UserSessionsBase.Server.NotifyUserSessionExtendedDataUpdateAsync(to.BlazeServerConnection, update);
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
        if (!ServerPlayers.TryRemove(userId, out var removed)) return false;
        Unindex(removed);
        return true;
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
        return ByConnection.TryGetValue(connectionId, out var player) && Listed(player) ? player : null;
    }

    // The player signed in on this connection (never one named by the request), or
    // ERR_AUTHENTICATION_REQUIRED: a command can arrive before sign-in finished, or after the
    // player was forgotten (disconnect, a failed database login).
    public static ServerPlayer RequirePlayer(BlazeRpcContext context) =>
        GetServerPlayerByConnectionId(context.Connection.ID) ??
        throw new BlazeRpcException(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);
    
    public static ServerPlayer? GetServerPlayerByUserId(long userId)
    {
        return ServerPlayers.GetValueOrDefault(userId);
    }

    public static ServerPlayer? GetServerPlayerByName(string name)
    {
        return ByName.TryGetValue(name, out var player) && Listed(player) ? player : null;
    }

    public static ServerGame? GetServerGame(ulong gameId)
    {
        return ServerGames.GetValueOrDefault(gameId);
    }

    // The game whose members include this player: of the games the player was put into
    // (ServerPlayer.Games, set before every join), one still on the server that holds it.
    public static ServerGame? GetServerGame(ServerPlayer serverPlayer) => GamesOf(serverPlayer).FirstOrDefault();

    // Every such game: a player should be in one, but a leave can lag a join.
    public static IEnumerable<ServerGame> GamesOf(ServerPlayer serverPlayer)
    {
        if (serverPlayer?.Games is not { } games) yield break;
        long id = serverPlayer.UserIdentification.mAccountId;
        foreach (var (game, _) in games)
        {
            if (ServerGames.TryGetValue(game.ReplicatedGameData.mGameId, out var listed) && ReferenceEquals(listed, game) &&
                game.ServerPlayers.TryGetValue(id, out var member) && ReferenceEquals(member, serverPlayer))
                yield return game;
        }
    }

    // A queued player is always held under its own account id (QueuedPlayer's constructor).
    public static QueuedPlayer? GetQueuedPlayer(ServerPlayer serverPlayer)
    {
        return serverPlayer != null && QueuedPlayers.TryGetValue(serverPlayer.UserIdentification.mAccountId, out var queued) &&
               queued.ServerPlayer.Equals(serverPlayer) ? queued : null;
    }
}