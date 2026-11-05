namespace Zamboni3;

public class Api
{
    private static readonly NLog.Logger Logger = NLog.LogManager.GetCurrentClassLogger();
    private readonly string _address;

    public Api()
    {
        _address = "http://0.0.0.0:"+Program.ZamboniConfig.ApiServerPort;
    }

    public async Task StartAsync()
    {
        var builder = WebApplication.CreateBuilder();
        var app = builder.Build();

        app.MapGet("/" + Program.ZamboniConfig.ApiServerIdentifier + "/status", () => Results.Json(new
        {
            serverVersion = Program.ZamboniConfig.ApiServerIdentifier,
            onlineUsersCount = ServerManager.GetServerPlayers().Count,
            onlineUsers = string.Join(", ", ServerManager.GetServerPlayers().Values.Select(serverPlayer => serverPlayer.UserIdentification.mName)),
            queuedUsers = ServerManager.GetQueuedPlayers().Count,
            activeGames = ServerManager.GetServerGames().Count
        }));

        // Observers (Observers.cs; observer-spec section 12, C1 and C2): a name and relay token for
        // a hidden copy that plays the game a player is in, and who watches which game. Only with
        // ObserverKey set, and only for a caller that has it.
        var config = Program.ZamboniConfig;
        var observerKey = config.ObserverKey;
        if (!string.IsNullOrEmpty(observerKey))
        {
            var path = "/" + config.ApiServerIdentifier + "/observers";
            bool KeyOk(HttpRequest request) => System.Security.Cryptography.CryptographicOperations.FixedTimeEquals(
                System.Text.Encoding.UTF8.GetBytes(request.Headers["X-Observer-Key"].ToString()), System.Text.Encoding.UTF8.GetBytes(observerKey));
            app.MapPost(path, async (HttpRequest request) =>
            {
                if (!KeyOk(request)) return Results.StatusCode(403);
                string? name;
                try { name = (await System.Text.Json.JsonSerializer.DeserializeAsync<System.Text.Json.JsonElement>(request.Body)).GetProperty("player").GetString(); }
                catch (Exception) { return Results.BadRequest(); }
                var player = string.IsNullOrEmpty(name) ? null : ServerManager.GetServerPlayerByName(name);
                var game = player == null ? null : ServerManager.GetServerGame(player);
                if (game == null || !game.ObserverRelay(out var relay)) return Results.NotFound();
                var gameId = game.ReplicatedGameData.mGameId;
                ObserverTicket ticket;
                // One at a time, so concurrent mints cannot pass the cap together.
                lock (Observers.MintLock)
                {
                    var now = DateTimeOffset.UtcNow;
                    if (Observers.Refusal(game, config.MaxObserversPerGame, config.ObserverAliasSlot, now) is { } status)
                    {
                        Logger.Info($"observer for game {gameId} refused: {status}");
                        return Results.StatusCode(status);
                    }
                    ticket = Observers.Mint(observerKey, gameId, now);
                }
                var delay = Observers.DelaySeconds(game);
                ZamboniDedicated.ObserverStream.SetDelay(gameId, delay);
                var mode = Observers.Mode(game);
                Logger.Info($"observer {ticket.Name} minted for game {gameId} ({mode}, {delay} s behind, {game.ReplicatedGameData.mGameState})");
                return Results.Json(new
                {
                    name = ticket.Name, token = ticket.Token, relay = $"{Util.GetUIntAsIPAddress(relay.mIp)}:{relay.mPort}",
                    gameId, mode, delay
                });
            });
            app.MapGet(path, (HttpRequest request) => !KeyOk(request)
                ? Results.StatusCode(403)
                : Results.Json(ServerManager.GetServerGames().Values.Where(g => !g.Observers.IsEmpty).ToDictionary(
                    g => g.ReplicatedGameData.mGameId.ToString(),
                    g => g.Observers.Values.Select(o => o.Player.UserIdentification.mName).Order(StringComparer.OrdinalIgnoreCase).ToList())));
            // C2b: every game a player can watch from their own game now (C8), watched or not, with
            // its delay, mode and the players watching it (minted copies are no one's gamertag).
            app.MapGet("/" + config.ApiServerIdentifier + "/spectatable", (HttpRequest request) => !KeyOk(request)
                ? Results.StatusCode(403)
                : Results.Json(ServerManager.GetServerGames().Values
                    .Where(g => Observers.Spectatable(g, config, DateTimeOffset.UtcNow))
                    .ToDictionary(g => g.ReplicatedGameData.mGameId.ToString(), g => new
                    {
                        delay = Observers.DelaySeconds(g),
                        mode = Observers.Mode(g),
                        watchers = g.Observers.Values.Where(o => o.Player.Observer?.Spectator == true)
                            .Select(o => o.Player.UserIdentification.mName).Order(StringComparer.OrdinalIgnoreCase).ToList()
                    })));
        }

        await app.RunAsync(_address);
    }
}