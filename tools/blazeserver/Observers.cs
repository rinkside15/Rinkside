#nullable enable
using System.Collections.Concurrent;
using System.Net;
using Blaze3SDK.Blaze.GameManager;
using ZamboniDedicated;

namespace Zamboni3;

// A pass for one observer (a hidden copy that plays a relay-hosted match from the relay's input
// stream; documentation/archive/netcode-research/observer-spec.md, sections 4 and 12). Its name signs in once,
// and only from an address that said its relay hello.
public sealed class ObserverTicket(string name, string token, ulong gameId, DateTimeOffset minted, DateTimeOffset expires)
{
    public string Name { get; } = name;
    public string Token { get; } = token;
    public ulong GameId { get; } = gameId;
    public DateTimeOffset Minted { get; } = minted;
    public DateTimeOffset Expires { get; } = expires;
    public bool Used { get; set; }
    // An in-game spectator (C8): a signed-in player's own session, watching under '@'+gamertag.
    public bool Spectator { get; init; }
    // Addresses whose relay hello carried this ticket's token (ObserverStream.Hello).
    public ConcurrentDictionary<IPAddress, bool> Hellos { get; } = new();
    // Done at the first hello (a sign-in waiting for it wakes then, no polling).
    public TaskCompletionSource HelloSeen { get; } = new(TaskCreationOptions.RunContinuationsAsynchronously);
    // A mid-match joiner's events since the match began, sent once its own join completes
    // (ServerGame.AddObserver, GameManager.ObserverMesh).
    public List<ServerGame.GameEvent>? Replay { get; set; }
}

public static class Observers
{
    // One key for Blaze's tickets and its relays, which read only NHL_DEDICATED_OBSERVER_KEY
    // (ObserverStream.Open): the file's ObserverKey goes into the variable, or with none in the
    // file the variable is the key (one variable turns observers on for a same-PC test:
    // scripts/e2e/otp_match.ps1 -Observer).
    public static void ShareKey(ZamboniConfig config)
    {
        if (string.IsNullOrEmpty(config.ObserverKey))
            config.ObserverKey = Environment.GetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY") ?? "";
        else
            Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", config.ObserverKey);
    }

    public static readonly TimeSpan Lifetime = TimeSpan.FromHours(6);
    // An unused ticket holds a place in its game's cap this long: the copy starts and walks its menus.
    public static readonly TimeSpan PendingWindow = TimeSpan.FromMinutes(5);
    private static readonly ConcurrentDictionary<string, ObserverTicket> Tickets = new(StringComparer.OrdinalIgnoreCase);
    private static int _next;
    private static long _sweptAt;
    // Observer sessions by Blaze connection id: every GameManager RPC asks whether its caller is
    // one, in O(1) (ServerManager.GetServerPlayerByConnectionId scans every player).
    public static readonly ConcurrentDictionary<long, ServerPlayer> Sessions = new();
    // Relay games in play by id (ServerGame.NoteState): the C2b endpoint reads these, not every game.
    public static readonly ConcurrentDictionary<ulong, ServerGame> InPlay = new();
    // Held around a cap check and the mint it allows, so concurrent mints cannot pass the cap together.
    public static readonly object MintLock = new();

    // A new name (or the one given) and the token the relay of gameId takes (ObserverToken, the
    // shared key). A spectator's ticket is used from the start: its session is already signed in.
    // A minted copy's ticket holds a place in `game` until it signs in (ServerGame.PendingObservers).
    public static ObserverTicket Mint(string key, ulong gameId, DateTimeOffset now, string? name = null, bool spectator = false,
                                      ServerGame? game = null)
    {
        name ??= "@Observer" + Interlocked.Increment(ref _next);
        var expires = now + Lifetime;
        var ticket = new ObserverTicket(name, ObserverToken.Make(key, gameId, expires.ToUnixTimeSeconds(), name), gameId, now, expires)
            { Spectator = spectator, Used = spectator };
        // Expired tickets go at most once a minute, not on every mint.
        if (now.UtcTicks - Interlocked.Read(ref _sweptAt) >= TimeSpan.TicksPerMinute)
        {
            Interlocked.Exchange(ref _sweptAt, now.UtcTicks);
            foreach (var (old, t) in Tickets)
                if (t.Expires <= now) Tickets.TryRemove(old, out _);
        }
        Tickets[name] = ticket;
        if (game != null && !spectator) game.PendingObservers[name] = now;
        return ticket;
    }

    // A relay of gameId took a hello for this name from this address.
    public static void NoteHello(ulong gameId, string name, IPAddress from)
    {
        if (!Tickets.TryGetValue(name, out var ticket) || ticket.GameId != gameId) return;
        ticket.Hellos[Normal(from)] = true;
        ticket.HelloSeen.TrySetResult();
    }

    // Until this name's relay hello came from this address, or the limit.
    public static async Task WaitHello(string name, IPAddress from, TimeSpan limit)
    {
        if (!Tickets.TryGetValue(name, out var ticket) || Said(ticket, from)) return;
        await Task.WhenAny(ticket.HelloSeen.Task, Task.Delay(limit));
    }

    public static bool HelloFrom(string name, IPAddress from) =>
        Tickets.TryGetValue(name, out var ticket) && Said(ticket, from);

    // One machine's loopback addresses are one sender: a same-PC game signs in to Blaze from
    // 127.0.0.1 while its stream comes from the address it binds (NHL_ONLINE_IP).
    private static bool Said(ObserverTicket ticket, IPAddress from)
    {
        from = Normal(from);
        return ticket.Hellos.ContainsKey(from) || IPAddress.IsLoopback(from) && ticket.Hellos.Keys.Any(IPAddress.IsLoopback);
    }

    private static IPAddress Normal(IPAddress ip) => ip.IsIPv4MappedToIPv6 ? ip.MapToIPv4() : ip;

    // The ticket of a pending, unused, unexpired name whose relay hello came from this address,
    // now used; else null.
    public static ObserverTicket? TryLogin(string name, DateTimeOffset now, IPAddress from)
    {
        if (!Tickets.TryGetValue(name, out var ticket) || ticket.Expires <= now || !Said(ticket, from)) return null;
        lock (ticket)
        {
            if (ticket.Used) return null;
            ticket.Used = true;
        }
        ServerManager.GetServerGame(ticket.GameId)?.PendingObservers.TryRemove(name, out _);
        return ticket;
    }

    // Observers in the game plus tickets for it minted lately and not yet signed in (its own few
    // pending names, not every ticket).
    public static int Taken(ServerGame game, DateTimeOffset now)
    {
        foreach (var (name, minted) in game.PendingObservers)
            if (now - minted >= PendingWindow) game.PendingObservers.TryRemove(name, out _);
        return game.Observers.Count + game.PendingObservers.Count;
    }

    // Why a game takes no new observer (the mint's HTTP status), or null when it takes one.
    // The game is relay-hosted (ServerGame.ObserverRelay); 404 is the caller's.
    public static int? Refusal(ServerGame game, int cap, bool aliasSlot, DateTimeOffset now)
    {
        var data = game.ReplicatedGameData;
        if (data.mGameState is not (GameState.INITIALIZING or GameState.PRE_GAME or GameState.IN_GAME)) return 409;
        // Private or invite-only: open to none of browsing, matchmaking or joining by player, as the
        // lobby had it (every match in progress is closed: ServerGame.LobbySettings).
        // HYPOTHESIS: that is how the game marks a private friend game.
        if ((game.LobbySettings & (GameSettings.OpenToBrowsing | GameSettings.OpenToMatchmaking | GameSettings.OpenToJoinByPlayer)) == 0)
            return 403;
        // Without the alias index the observer needs the last slot, which a full lobby's player holds.
        if (!aliasSlot && game.Observers.IsEmpty && game.ReplicatedGamePlayers.Values.Any(p => p.mSlotId == game.ObserverSlot(false))) return 403;
        if (Taken(game, now) >= cap) return 429;
        return null;
    }

    // A match a signed-in player may watch from their own game (C8): in play, on a relay with an
    // input stream, observers on, and the game takes one now.
    public static bool Spectatable(ServerGame game, ZamboniConfig config, DateTimeOffset now) =>
        !string.IsNullOrEmpty(config.ObserverKey) && game.ReplicatedGameData.mGameState == GameState.IN_GAME &&
        game.ObserverRelay(out _) && Refusal(game, config.MaxObserversPerGame, config.ObserverAliasSlot, now) == null;

    // The observer leaves its game: out of the observers, its relay stream closed, and an in-game
    // spectator's session a player's again. False when it was in no game.
    public static bool Leave(ServerPlayer observer)
    {
        if (observer.Observer is not { } ticket) return false;
        var game = ServerManager.GetServerGame(ticket.GameId);
        bool was = game?.Observers.TryRemove(observer.UserIdentification.mAccountId, out _) == true;
        if (was) game!.WatchCountChanged();
        ObserverStream.Revoke(ticket.GameId, ticket.Name);
        // C11: a relay on a node hears it over the node link.
        if (game != null && GameServerCommunicator.Link is NodeLinkProvider nodes && Guid.TryParse(game.ReplicatedGameData.mUUID, out var uuid))
            _ = nodes.Server.Revoke(uuid, ticket.Name);
        if (ticket.Spectator)
        {
            observer.Observer = null;
            Forget(observer);
        }
        return was;
    }

    // Its session is no observer's any more (a spectator left, or the connection closed).
    public static void Forget(ServerPlayer player) =>
        Sessions.TryRemove(new KeyValuePair<long, ServerPlayer>(player.BlazeServerConnection.ProtoFireConnection.ID, player));

    // What the observer's copy walks to reach the match (C4's NHL_OBSERVER_MODE), from the
    // game's OSDK_gameMode: 1 Versus, 6 HUT, anything else (Team Play 3, club 5) team play.
    public static string Mode(ServerGame game) =>
        game.ReplicatedGameData.mGameAttribs?.GetValueOrDefault("OSDK_gameMode") switch
        {
            "1" => "versus",
            "6" => "hut",
            _ => "teamplay"
        };

    // Seconds the relay holds frames back: none, for every game (spectating as close to live as
    // possible, the user's call; it was 30 s ranked and club, 5 s otherwise).
    public const int DelaySeconds = 0;

    // The roster an observer's NotifyGameSetup carries: the players by slot, then its own entry.
    public static List<T> Roster<T>(IEnumerable<T> players, Func<T, int> slot, T observer) =>
        players.OrderBy(slot).Append(observer).ToList();
}
