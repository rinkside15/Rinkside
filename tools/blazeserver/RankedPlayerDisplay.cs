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
            return new Display($"{name} [ELO: {elo.ToString(CultureInfo.InvariantCulture)}]", color, glow);
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or NotSupportedException or UriFormatException or InvalidOperationException)
        {
            // No made-up default rating when the rating service is unavailable.
            return null;
        }
    }

    private static int? Rgb(JsonElement tag, string key) =>
        tag.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.Number &&
        v.TryGetInt32(out var rgb) && rgb is >= 0 and <= 0xFFFFFF ? rgb : null;
}
