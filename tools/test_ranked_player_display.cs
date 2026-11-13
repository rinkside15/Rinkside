using System;
using System.Collections.Generic;
using System.Net;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;
using Zamboni3;

internal static class RankedPlayerDisplayTests
{
    private sealed class Handler : HttpMessageHandler
    {
        public string Body = "";
        public HttpStatusCode Status = HttpStatusCode.OK;
        public Exception? Error;
        public int Calls;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            ++Calls;
            if (Error != null) throw Error;
            return Task.FromResult(new HttpResponseMessage(Status)
            {
                Content = new StringContent(Body, System.Text.Encoding.UTF8, "application/json")
            });
        }
    }

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    public static async Task Main()
    {
        int count = 0;
        foreach (var body in new[] { "{}", "[]", "null", "not json",
            "{\"username\":\"Other\",\"rating\":1000}",
            "{\"username\":\"HostA\",\"rating\":\"1000\"}",
            "{\"username\":\"HostA\",\"rating\":1234.5}",
            "{\"username\":\"HostA\",\"rating\":999999999999}" })
        {
            using var handler = new Handler { Body = body };
            using var http = new HttpClient(handler);
            Check(await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "HostA") == null,
                  "invalid response must keep the plain name");
            ++count;
        }
        foreach (var error in new Exception[] { new HttpRequestException("fixture unavailable"), new TaskCanceledException() })
        {
            using var handler = new Handler { Error = error };
            using var http = new HttpClient(handler);
            Check(await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "HostA") == null, "error fallback");
            ++count;
        }
        using (var handler = new Handler { Status = HttpStatusCode.NotFound })
        using (var http = new HttpClient(handler))
        {
            Check(await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "HostA") == null, "missing player fallback");
            Check(await RankedPlayerDisplay.FetchAsync(http, "", "HostA") == null, "missing service fallback");
            Check(await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "") == null, "missing user fallback");
            Check(handler.Calls == 1, "empty configuration must not query the service");
            count += 3;
        }
        var authoritative = new SortedDictionary<string, string> {
            [RankedPlayerDisplay.Attribute] = "HostA [ELO: 1234]", ["old"] = "value" };
        var incoming = new SortedDictionary<string, string> { ["OSDK_playerMyTeam"] = "6" };
        var updated = RankedPlayerDisplay.PreserveAttribute(authoritative, incoming);
        Check(updated[RankedPlayerDisplay.Attribute] == "HostA [ELO: 1234]", "team change dropped Elo");
        Check(updated["OSDK_playerMyTeam"] == "6" && !updated.ContainsKey("old"), "other attribute semantics changed");
        Check(!incoming.ContainsKey(RankedPlayerDisplay.Attribute), "incoming request mutated");
        incoming[RankedPlayerDisplay.Attribute] = "HostA [ELO: 9999]";
        Check(RankedPlayerDisplay.PreserveAttribute(authoritative, incoming)[RankedPlayerDisplay.Attribute] == "HostA [ELO: 1234]", "client spoofed Elo");
        Check(!RankedPlayerDisplay.PreserveAttribute(new(), incoming).ContainsKey(RankedPlayerDisplay.Attribute), "unranked client injected Elo");
        authoritative[RankedPlayerDisplay.GlowAttribute] = "16718362";
        incoming[RankedPlayerDisplay.ColorAttribute] = "16730184";
        incoming[RankedPlayerDisplay.GlowAttribute] = "1";
        var tagged = RankedPlayerDisplay.PreserveAttribute(authoritative, incoming);
        Check(!tagged.ContainsKey(RankedPlayerDisplay.ColorAttribute), "client spoofed a tag color");
        Check(tagged[RankedPlayerDisplay.GlowAttribute] == "16718362", "team change dropped or replaced the glow");
        count += 7;
        Console.WriteLine($"PASS: {count} ranked display lookup checks (fixture HTTP handler; no network requests)");
    }
}
