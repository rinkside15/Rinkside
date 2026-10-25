using System.Collections.Generic;
using System.Globalization;
using System.Net.Http.Json;
using System.Text.Json;

namespace Zamboni3;

// Presentation data only: never replace the persona or replicated player name.
public static class RankedPlayerDisplay
{
    public const string Attribute = "RS_displayName";
    // Gamertag tag style (0xRRGGBB as decimal text): rank or role color, optional glow.
    public const string ColorAttribute = "RS_nameColor";
    public const string GlowAttribute = "RS_nameGlow";
    private static readonly string[] Attributes = { Attribute, ColorAttribute, GlowAttribute };
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(2) };

    public sealed record Display(string Label, int? Color, int? Glow)
    {
        public void ApplyTo(IDictionary<string, string> attributes)
        {
            attributes[Attribute] = Label;
            if (Color is int color) attributes[ColorAttribute] = color.ToString(CultureInfo.InvariantCulture);
            if (Glow is int glow) attributes[GlowAttribute] = glow.ToString(CultureInfo.InvariantCulture);
        }
    }

    // Team/ready updates replace the player attribute map. Keep the server's
    // labels across those updates and reject labels supplied by a client.
    public static SortedDictionary<string, string> PreserveAttribute(
        SortedDictionary<string, string> current, SortedDictionary<string, string> incoming)
    {
        var result = new SortedDictionary<string, string>(incoming);
        foreach (var key in Attributes)
        {
            result.Remove(key);
            if (current.TryGetValue(key, out var value)) result[key] = value;
        }
        return result;
    }

    public static Task<Display?> FetchAsync(string baseUrl, string name) => FetchAsync(Http, baseUrl, name);

    public static async Task<Display?> FetchAsync(HttpClient http, string baseUrl, string name)
    {
        if (string.IsNullOrWhiteSpace(baseUrl) || string.IsNullOrEmpty(name)) return null;
        try
        {
            using var response = await http.GetAsync(
                $"{baseUrl.TrimEnd('/')}/api/players/{Uri.EscapeDataString(name)}");
            if (!response.IsSuccessStatusCode) return null;
            var body = await response.Content.ReadFromJsonAsync<JsonElement>();
            if (body.ValueKind != JsonValueKind.Object ||
                !body.TryGetProperty("username", out var user) || user.ValueKind != JsonValueKind.String ||
                !string.Equals(user.GetString(), name, StringComparison.OrdinalIgnoreCase) ||
                !body.TryGetProperty("rating", out var rating) || rating.ValueKind != JsonValueKind.Number ||
                !rating.TryGetInt32(out var elo)) return null;
            int? color = null, glow = null;
            // An older match server has no tag; the label still shows.
            if (body.TryGetProperty("tag", out var tag) && tag.ValueKind == JsonValueKind.Object)
            {
                color = Rgb(tag, "color");
                glow = color == null ? null : Rgb(tag, "glow");
            }
            // The rank as a text badge before the rating; still in placement games: no rating yet.
            var rank = body.TryGetProperty("rank", out var rankName) && rankName.ValueKind == JsonValueKind.String
                ? rankName.GetString()!.ToUpperInvariant() : "";
            var label = rank.Length > 0 && rank != "UNRANKED"
                ? $"{name} [{rank} {elo.ToString(CultureInfo.InvariantCulture)}]"
                : $"{name} [ELO: {elo.ToString(CultureInfo.InvariantCulture)}]";
            if (body.TryGetProperty("placement", out var placement) && placement.ValueKind == JsonValueKind.Object &&
                placement.TryGetProperty("played", out var played) && played.TryGetInt32(out var p) &&
                placement.TryGetProperty("required", out var required) && required.TryGetInt32(out var r) &&
                p >= 0 && r > 0 && p < r)
                label = $"{name} [PLACEMENT {p.ToString(CultureInfo.InvariantCulture)}/{r.ToString(CultureInfo.InvariantCulture)}]";
            return new Display(label, color, glow);
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or NotSupportedException or UriFormatException or InvalidOperationException)
        {
            // No made-up default rating when the rating service is unavailable.
            return null;
        }
    }

    public sealed record HeadToHead(int Wins, int Losses, int Draws)
    {
        public int Games => Wins + Losses + Draws;
        // Appended to a player's label: their record against the other player.
        public string Suffix => Games == 0 ? "" :
            $" H2H {Wins.ToString(CultureInfo.InvariantCulture)}-{Losses.ToString(CultureInfo.InvariantCulture)}" +
            (Draws == 0 ? "" : $"-{Draws.ToString(CultureInfo.InvariantCulture)}");
    }

    public static Task<HeadToHead?> FetchHeadToHeadAsync(string baseUrl, string name, string opponent) =>
        FetchHeadToHeadAsync(Http, baseUrl, name, opponent);

    // GET /api/players/<name>/vs/<opponent>: counted games between the two.
    public static async Task<HeadToHead?> FetchHeadToHeadAsync(HttpClient http, string baseUrl, string name, string opponent)
    {
        if (string.IsNullOrWhiteSpace(baseUrl) || string.IsNullOrEmpty(name) || string.IsNullOrEmpty(opponent)) return null;
        try
        {
            using var response = await http.GetAsync(
                $"{baseUrl.TrimEnd('/')}/api/players/{Uri.EscapeDataString(name)}/vs/{Uri.EscapeDataString(opponent)}");
            if (!response.IsSuccessStatusCode) return null;
            var body = await response.Content.ReadFromJsonAsync<JsonElement>();
            if (body.ValueKind != JsonValueKind.Object ||
                !body.TryGetProperty("player", out var player) || player.ValueKind != JsonValueKind.String ||
                !string.Equals(player.GetString(), name, StringComparison.OrdinalIgnoreCase)) return null;
            int Count(string key) => body.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Number &&
                                     v.TryGetInt32(out var n) && n >= 0 ? n : -1;
            int wins = Count("wins"), losses = Count("losses"), draws = Count("draws");
            return wins < 0 || losses < 0 || draws < 0 ? null : new HeadToHead(wins, losses, draws);
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or NotSupportedException or UriFormatException or InvalidOperationException)
        {
            return null;
        }
    }

    private static int? Rgb(JsonElement tag, string key) =>
        tag.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Number &&
        v.TryGetInt32(out var rgb) && rgb is >= 0 and <= 0xFFFFFF ? rgb : null;
}
