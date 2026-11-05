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

        // Observers (Observers.cs): a name and relay token for a hidden copy that plays the game a
        // player is in. Only with ObserverKey set, and only for a caller that has it.
        var observerKey = Program.ZamboniConfig.ObserverKey;
        if (!string.IsNullOrEmpty(observerKey))
            app.MapPost("/" + Program.ZamboniConfig.ApiServerIdentifier + "/observers", async (HttpRequest request) =>
            {
                var given = System.Text.Encoding.UTF8.GetBytes(request.Headers["X-Observer-Key"].ToString());
                if (!System.Security.Cryptography.CryptographicOperations.FixedTimeEquals(given, System.Text.Encoding.UTF8.GetBytes(observerKey)))
                    return Results.StatusCode(403);
                string? name;
                try { name = (await System.Text.Json.JsonSerializer.DeserializeAsync<System.Text.Json.JsonElement>(request.Body)).GetProperty("player").GetString(); }
                catch (Exception) { return Results.BadRequest(); }
                var player = string.IsNullOrEmpty(name) ? null : ServerManager.GetServerPlayerByName(name);
                var game = player == null ? null : ServerManager.GetServerGame(player);
                if (game?.Instance is not { } relay) return Results.NotFound();
                if (game.ReplicatedGameData.mGameState is not (Blaze3SDK.Blaze.GameManager.GameState.INITIALIZING or Blaze3SDK.Blaze.GameManager.GameState.PRE_GAME))
                    return Results.Conflict();
                var ticket = Observers.Mint(observerKey, game.ReplicatedGameData.mGameId, DateTimeOffset.UtcNow);
                Logger.Info($"observer {ticket.Name} minted for game {ticket.GameId}");
                return Results.Json(new { name = ticket.Name, token = ticket.Token, relay = $"{Util.GetUIntAsIPAddress(relay.mIp)}:{relay.mPort}" });
            });

        await app.RunAsync(_address);
    }
}