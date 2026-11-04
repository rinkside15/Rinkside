#nullable enable
using System.Net.Http.Json;
using Blaze3SDK.Blaze.GameManager;
using NLog;
using ZamboniDedicated.Telemetry;
using ZProtocol;

namespace Zamboni3;

// Sends telemetry to the match server (POST /api/server/telemetry, NDJSON, at most 256 KB a
// request): the relays' lines (RelayTelemetry) and the Blaze server's own game events, every
// 10 s and as a match ends. When the match server can't be reached what was queued is dropped:
// nothing waits on it and nothing piles up. Slots only, never names, addresses or account ids.
// On unless Telemetry is false or MatchServerUrl / MatchServerKey are unset.
public static class TelemetryForwarder
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(5) };
    private static readonly TimeSpan Interval = TimeSpan.FromSeconds(10);
    private static bool _failing;

    public static void Start()
    {
        var config = Program.ZamboniConfig;
        if (!config.Telemetry || string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        TelemetrySink.Enabled = true;
        _ = Task.Run(() => Run(config.MatchServerUrl.TrimEnd('/') + "/api/server/telemetry", config.MatchServerKey));
    }

    private static async Task Run(string url, string key)
    {
        while (true)
        {
            await TelemetrySink.Wake.WaitAsync(Interval);
            while (TelemetrySink.TakeBatch() is { } body)
            {
                if (await Send(url, key, body)) continue;
                TelemetrySink.DropQueued();
                break;
            }
        }
    }

    private static async Task<bool> Send(string url, string key, string body)
    {
        try
        {
            // A body with its length (not chunked): the match server is Python's http.server.
            using var message = new HttpRequestMessage(HttpMethod.Post, url)
            {
                Content = new StringContent(body, System.Text.Encoding.UTF8, "application/x-ndjson")
            };
            message.Headers.Add("X-Server-Key", key);
            using var response = await Http.SendAsync(message);
            response.EnsureSuccessStatusCode();
            var answer = await response.Content.ReadFromJsonAsync<System.Text.Json.JsonElement>();
            if (answer.TryGetProperty("rejected", out var rejected) && rejected.GetInt32() > 0)
                Logger.Warn($"telemetry: the match server rejected {rejected.GetInt32()} line(s)");
            if (_failing) Logger.Info($"telemetry: the match server answers again ({TelemetrySink.Dropped} lines dropped so far)");
            _failing = false;
            return true;
        }
        catch (Exception e)
        {
            if (!_failing) Logger.Warn($"telemetry not sent, dropping it until the match server answers: {e.Message}");
            _failing = true;
            return false;
        }
    }

    private static void Event(ServerGame game, string evt, int? slot = null, string? reason = null, object? detail = null) =>
        TelemetrySink.Event("blaze", game.ReplicatedGameData.mGameId, evt, slot, reason, detail);

    private static string? Attribute(ServerGame game, string name) =>
        game.ReplicatedGameData.mGameAttribs != null && game.ReplicatedGameData.mGameAttribs.TryGetValue(name, out var value) ? value : null;

    // The game is made: its mode, topology and version. (Blaze sees no player's platform: every
    // copy reports the same Xbox 360 client.)
    public static void Created(ServerGame game, ZamboniTopology topology, bool matchmade) =>
        Event(game, "topology", detail: new
        {
            mode = Attribute(game, "OSDK_gameMode"), topology = topology.ToString(), ranked = ResultForwarder.IsRanked(game),
            eashl = ResultForwarder.IsEashl(game), capacity = game.ReplicatedGameData.mMaxPlayerCapacity, matchmade,
            protocol = game.ReplicatedGameData.mGameProtocolVersionString
        });

    // D3: a player joined, and the slot order of the roster their game was set up with.
    public static void Joined(ServerGame game, byte slot, IEnumerable<ReplicatedGamePlayer> roster)
    {
        Event(game, "join", slot, detail: new { state = game.ReplicatedGameData.mGameState.ToString(), players = game.ReplicatedGamePlayers.Count });
        Event(game, "roster_order", slot, detail: new { slots = roster.Select(p => p.mSlotId).ToArray() });
    }

    public static void Left(ServerGame game, long accountId, PlayerRemovedReason reason) =>
        Event(game, "leave", Slot(game, accountId), reason.ToString());

    // A game sent its report: the reporter's slot.
    public static void Reported(ulong gameId, long accountId, string status)
    {
        if (ServerManager.GetServerGame(gameId) is { } game) Event(game, "end", Slot(game, accountId), "report", new { status });
    }

    public static void Ended(ServerGame game) => Event(game, "end");

    private static int? Slot(ServerGame game, long accountId) =>
        game.ReplicatedGamePlayers.TryGetValue(accountId, out var player) ? player.mSlotId : null;
}
