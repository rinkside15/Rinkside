using System.Collections.Generic;
using System.Globalization;
using System.Net.Http.Json;
using System.Text.Json;

namespace Zamboni3;

// Presentation data only: never replace the persona or replicated player name.
public static class RankedPlayerDisplay
{
    public const string Attribute = "RS_displayName";
    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(2) };

    // Team/ready updates replace the player attribute map. Keep the server's
    // label across those updates and reject labels supplied by a client.
    public static SortedDictionary<string, string> PreserveAttribute(
        SortedDictionary<string, string> current, SortedDictionary<string, string> incoming)
    {
        var result = new SortedDictionary<string, string>(incoming);
        result.Remove(Attribute);
        if (current.TryGetValue(Attribute, out var label)) result[Attribute] = label;
        return result;
    }

    public static Task<string?> FetchAsync(string baseUrl, string name) => FetchAsync(Http, baseUrl, name);

    public static async Task<string?> FetchAsync(HttpClient http, string baseUrl, string name)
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
            return $"{name} [ELO: {elo.ToString(CultureInfo.InvariantCulture)}]";
        }
        catch (Exception e) when (e is HttpRequestException or TaskCanceledException or JsonException or NotSupportedException or UriFormatException or InvalidOperationException)
        {
            // No made-up default rating when the rating service is unavailable.
            return null;
        }
    }
}
