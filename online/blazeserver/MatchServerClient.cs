using System.Net.Http.Json;
using System.Text.Json;
using NLog;

namespace Zamboni3;

// Read-only lookups on the match server (online/matchserver): the accounts and their
// ratings, for the game's leaderboards. Answers are kept for a short while so a
// leaderboard screen paging through rows asks once.
public static class MatchServerClient
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(5) };
    private static readonly TimeSpan CacheFor = TimeSpan.FromSeconds(30);
    private static readonly object Lock = new();
    private static (DateTime At, List<PlayerRecord> Players)? _players;
    // The fetch under way: requests while the list is stale share it.
    private static Task<List<PlayerRecord>>? _fetch;

    // Status: what the match server knows the player is doing (RinkSide open), null when offline.
    public record PlayerRecord(string Name, int Rating, int Games, int Wins, int Losses, int Draws, string Rank,
                               string? Status);

    // Every account, best rating first (accounts without games at the starting rating).
    public static Task<List<PlayerRecord>> Players()
    {
        lock (Lock)
        {
            if (_players is { } cached && DateTime.UtcNow - cached.At < CacheFor) return Task.FromResult(cached.Players);
            // Task.Run: the fetch never finishes inside this lock, before _fetch is set.
            return _fetch ??= Task.Run(Fetch);
        }
    }

    private static async Task<List<PlayerRecord>> Fetch()
    {
        var players = new List<PlayerRecord>();
        var failed = false;
        var url = Program.ZamboniConfig.MatchServerUrl;
        if (!string.IsNullOrEmpty(url))
        {
            try
            {
                var body = await Http.GetFromJsonAsync<JsonElement>($"{url.TrimEnd('/')}/api/players");
                foreach (var p in body.GetProperty("players").EnumerateArray())
                    players.Add(new PlayerRecord(p.GetProperty("username").GetString() ?? "",
                        p.GetProperty("rating").GetInt32(), p.GetProperty("games").GetInt32(),
                        p.GetProperty("wins").GetInt32(), p.GetProperty("losses").GetInt32(),
                        p.GetProperty("draws").GetInt32(),
                        p.TryGetProperty("rank", out var rank) ? rank.GetString() ?? "Unranked" : "Unranked",
                        p.TryGetProperty("status", out var status) && status.ValueKind == JsonValueKind.String
                            ? status.GetString() : null));
            }
            catch (Exception e)
            {
                Logger.Warn($"match server players: {e.Message}");
                failed = true;
            }
        }
        lock (Lock)
        {
            // A failed fetch keeps the last list (tried again after CacheFor), not an empty board.
            if (failed && _players is { } last) players = last.Players;
            _players = (DateTime.UtcNow, players);
            _fetch = null;
        }
        return players;
    }
}
