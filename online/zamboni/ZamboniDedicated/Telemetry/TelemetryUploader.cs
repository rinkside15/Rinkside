using System.Net.Http;
using System.Net.Http.Json;
using System.Text.Json;
using NLog;

namespace ZamboniDedicated.Telemetry;

// Drains TelemetrySink to the match server (POST <url>, NDJSON, X-Server-Key). When the match
// server can't be reached, or answers with an error, what was queued is dropped: nothing waits
// on it and nothing piles up. Kept apart from the Blaze server's TelemetryForwarder so it can be tested.
public sealed class TelemetryUploader
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly TimeSpan Interval = TimeSpan.FromSeconds(10);
    private readonly HttpClient _http;
    private readonly string _url, _key;
    private bool _failing;

    public TelemetryUploader(string url, string key, HttpClient http)
    {
        _url = url;
        _key = key;
        _http = http;
    }

    public async Task Run()
    {
        while (true)
        {
            await TelemetrySink.Wake.WaitAsync(Interval);
            await Flush();
        }
    }

    // Sends everything queued; the first failure drops the rest.
    public async Task Flush()
    {
        while (TelemetrySink.TakeBatch() is { } body)
        {
            if (await Send(body)) continue;
            TelemetrySink.CountDropped(body);
            TelemetrySink.DropQueued();
            break;
        }
    }

    private async Task<bool> Send(string body)
    {
        try
        {
            // A body with its length (not chunked): the match server is Python's http.server.
            using var message = new HttpRequestMessage(HttpMethod.Post, _url)
            {
                Content = new StringContent(body, System.Text.Encoding.UTF8, "application/x-ndjson")
            };
            message.Headers.Add("X-Server-Key", _key);
            using var response = await _http.SendAsync(message);
            response.EnsureSuccessStatusCode();
            if (_failing) Logger.Info($"telemetry: the match server answers again ({TelemetrySink.Dropped} lines dropped so far)");
            _failing = false;
            await ReportRejected(response);
            return true;
        }
        catch (Exception e)
        {
            if (!_failing) Logger.Warn($"telemetry not sent, dropping it until the match server answers: {e.Message}");
            _failing = true;
            return false;
        }
    }

    // The batch was accepted by HTTP status; an odd answer body only loses the rejected count.
    private static async Task ReportRejected(HttpResponseMessage response)
    {
        try
        {
            var answer = await response.Content.ReadFromJsonAsync<JsonElement>();
            if (answer.TryGetProperty("rejected", out var rejected) && rejected.TryGetInt32(out var count) && count > 0)
                Logger.Warn($"telemetry: the match server rejected {count} line(s)");
        }
        catch (Exception) { }
    }
}
