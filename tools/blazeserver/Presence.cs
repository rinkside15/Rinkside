using System.Timers;
using Blaze3SDK.Blaze.GameManager;
using NLog;
using Timer = System.Timers.Timer;

namespace Zamboni3;

// What each signed-in player is doing ("In menus", "Queue: Ranked", "Playing Team Play"),
// for the in-game leaderboard's Status column (StatsComponent) and, sent to the match
// server every few seconds, for the F1 menu, RinkSide and the website (/api/online); the
// lobby rooms and who is in them go with it (the website's Lobbies, /api/lobbies).
public static class Presence
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(5) };
    private static readonly Timer Timer;
    private static string _lastSent = "";
    private static DateTime _lastSentAt = DateTime.MinValue;

    // The match server drops statuses it hasn't heard again for a while (PRESENCE_TTL there).
    private static readonly TimeSpan Resend = TimeSpan.FromSeconds(20);

    static Presence()
    {
        Timer = new Timer(5000);
        Timer.Elapsed += (_, _) => _ = Push();
        Timer.AutoReset = true;
    }

    public static void Start() => Timer.Enabled = true;

    // A search's or a game's mode, from its OSDK_gameMode (and ClubRules, which EASHL's
    // searches set and Online Team Play leaves "abstain"; both are mode 3).
    private static string ModeName(string mode, string clubRules, bool ranked) => mode switch
    {
        "1" => ranked ? "Ranked" : "Versus",
        "3" => clubRules is "" or "abstain" ? "Team Play" : "EASHL Drop-In",
        "5" => "EASHL Club",
        "6" => "HUT",
        _ => "Online"
    };

    private static string Rule(StartMatchmakingRequest request, string name)
    {
        var prefs = request.mCriteriaData.mGenericRulePrefsList.Find(p => p.mRuleName.Equals(name));
        return prefs.mDesiredValues is { Count: > 0 } ? prefs.mDesiredValues[0] : "";
    }

    // A signed-in player's status.
    public static string StatusOf(ServerPlayer player)
    {
        if (ServerManager.GetQueuedPlayer(player) is { } queued)
        {
            var search = queued.StartMatchmakingRequest;
            return "Queue: " + ModeName(Rule(search, "OSDK_gameMode"), Rule(search, "ClubRules"),
                                         search.mGameSettings.HasFlag(GameSettings.Ranked));
        }
        if (ServerManager.GetServerGame(player) is { } game)
        {
            var attribs = game.ReplicatedGameData.mGameAttribs;
            var mode = ModeName(attribs?.GetValueOrDefault("OSDK_gameMode") ?? "",
                                attribs?.GetValueOrDefault("ClubRules") ?? "", ResultForwarder.IsRanked(game));
            return game.ReplicatedGameData.mGameState == GameState.IN_GAME ? "Playing " + mode : "Lobby: " + mode;
        }
        return "In menus";
    }

    // The status of the signed-in player with this name, else null.
    public static string? StatusOf(string name) =>
        ServerManager.GetServerPlayerByName(name) is { } player ? StatusOf(player) : null;

    // Online is only for the newest release: the match server names the games signed in
    // from an older one ("outdated", once a new release is published). They are signed out
    // here, not in the middle of a game: one in a game goes once it ends. Signing in again
    // is refused (/api/server/verify), so they restart RinkSide, which updates.
    private static void SignOutOutdated(string reply)
    {
        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(reply);
            if (!doc.RootElement.TryGetProperty("outdated", out var names) ||
                names.ValueKind != System.Text.Json.JsonValueKind.Array) return;
            foreach (var item in names.EnumerateArray())
            {
                if (item.GetString() is not { Length: > 0 } name ||
                    ServerManager.GetServerPlayerByName(name) is not { } player) continue;
                if (ServerManager.GetServerGame(player) is { } game &&
                    game.ReplicatedGameData.mGameState == GameState.IN_GAME) continue;
                Logger.Info($"{name}: signed out, a newer release of RinkSide is out");
                var connection = player.BlazeServerConnection;
                _ = Task.Run(async () =>
                {
                    // The game's own "signed out" (it takes the player out of online), then
                    // the connection: closing it alone, the game dials again unnoticed.
                    try
                    {
                        await Blaze3SDK.Components.UserSessionsBase.Server.NotifyUserSessionDisconnectedAsync(connection,
                            new Blaze3SDK.Blaze.UserSessionDisconnectReason
                            {
                                mDisconnectReason = Blaze3SDK.Blaze.UserSessionDisconnectReason.DisconnectReason.DUPLICATE_LOGIN
                            });
                    }
                    catch (Exception e)
                    {
                        Logger.Warn($"{name}: sign-out notice not sent: {e.Message}");
                    }
                    await Task.Delay(2000);
                    connection.ProtoFireConnection.Disconnect();
                });
            }
        }
        catch (Exception e)
        {
            Logger.Warn($"presence: outdated games not signed out: {e.Message}");
        }
    }

    private static async Task Push()
    {
        var config = Program.ZamboniConfig;
        if (string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        try
        {
            var players = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var player in ServerManager.GetServerPlayers().Values)
                if (!string.IsNullOrEmpty(player.UserIdentification.mName))
                    players[player.UserIdentification.mName] = StatusOf(player);
            // With the lobby rooms and their members, for the website.
            var rooms = Components.Blaze.RoomsComponent.Snapshot();
            var body = System.Text.Json.JsonSerializer.Serialize(new { players, rooms });
            if (body == _lastSent && DateTime.UtcNow - _lastSentAt < Resend) return;
            using var message = new HttpRequestMessage(HttpMethod.Post,
                config.MatchServerUrl.TrimEnd('/') + "/api/server/presence")
            {
                Content = new StringContent(body, System.Text.Encoding.UTF8, "application/json")
            };
            message.Headers.Add("X-Server-Key", config.MatchServerKey);
            var response = await Http.SendAsync(message);
            if (!response.IsSuccessStatusCode)
            {
                Logger.Warn($"presence: match server answered {(int)response.StatusCode}");
                return;
            }
            _lastSent = body;
            _lastSentAt = DateTime.UtcNow;
            SignOutOutdated(await response.Content.ReadAsStringAsync());
        }
        catch (Exception e)
        {
            Logger.Warn($"presence not sent: {e.Message}");
        }
    }
}
