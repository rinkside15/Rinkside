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
                    ticket = Observers.Mint(observerKey, gameId, now, game: game);
                }
                var delay = Observers.DelaySeconds;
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
            // The lobby player card's Team Play line (EashlStats.TeamPlayLine), asked for by the
            // match server's /api/players/<name>/otp: 404 for a name the server never saw.
            app.MapGet("/" + config.ApiServerIdentifier + "/players/{name}/otp", async (HttpRequest request, string name) =>
            {
                if (!KeyOk(request)) return Results.StatusCode(403);
                if (name.Length is 0 or > 40) return Results.BadRequest();
                var id = KnownUsers.IdByName(name);
                if (id == 0) return Results.NotFound();
                try
                {
                    var line = await EashlStats.TeamPlayLine(id);
                    return Results.Json(new
                    {
                        games = line.Games, wins = line.Wins, losses = line.Losses,
                        otl = line.OvertimeLosses, points = line.Points, goals = line.Goals, assists = line.Assists,
                        // The player level (EashlStats.Level): level 1..100, XP into it and what it takes.
                        level = line.Level.Number, level_xp = line.Level.Into, level_next = line.Level.Next, xp = line.Xp,
                        // The latest game's XP in parts (the post-match level card).
                        last_game = line.Last.GameId, last_xp_game = line.Last.Game, last_xp_win = line.Last.Win,
                        last_xp_grade = line.Last.Grade, last_xp_stats = line.Last.Stats
                    });
                }
                catch (Exception e)
                {
                    Logger.Warn($"otp line for {name}: {e.Message}");
                    return Results.StatusCode(503);
                }
            });
            // C2b: every game a player can watch from their own game now (C8), watched or not, with
            // its delay, mode and the players watching it (minted copies are no one's gamertag).
            app.MapGet("/" + config.ApiServerIdentifier + "/spectatable", (HttpRequest request) => !KeyOk(request)
                ? Results.StatusCode(403)
                : Results.Json(Observers.InPlay.Values
                    .Where(g => Observers.Spectatable(g, config, DateTimeOffset.UtcNow))
                    .ToDictionary(g => g.ReplicatedGameData.mGameId.ToString(), g => new
                    {
                        delay = Observers.DelaySeconds,
                        mode = Observers.Mode(g),
                        watchers = g.Observers.Values.Where(o => o.Player.Observer?.Spectator == true)
                            .Select(o => o.Player.UserIdentification.mName).Order(StringComparer.OrdinalIgnoreCase).ToList(),
                        // Who may stream it to the website (the match server's broadcast.rs).
                        players = g.ServerPlayers.Values.Select(p => p.UserIdentification.mName)
                            .Order(StringComparer.OrdinalIgnoreCase).ToList()
                    })));
        }

        await app.RunAsync(_address);
    }
}