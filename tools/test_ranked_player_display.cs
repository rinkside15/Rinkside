using System;
using System.Collections.Generic;
using System.Globalization;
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
        public Uri? Requested;
        public int Calls;
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            Requested = request.RequestUri;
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
        foreach (var fixture in new[] {
            ("HostA", "{\"username\":\"HostA\",\"rating\":1234}", "HostA [ELO: 1234]"),
            ("GuestB", "{\"username\":\"GuestB\",\"rating\":987}", "GuestB [ELO: 987]"),
            ("FirstGame", "{\"username\":\"FirstGame\",\"rating\":1000}", "FirstGame [ELO: 1000]"),
            ("MiXeD", "{\"username\":\"mixed\",\"rating\":0}", "MiXeD [ELO: 0]") })
        {
            using var handler = new Handler { Body = fixture.Item2 };
            using var http = new HttpClient(handler);
            CultureInfo.CurrentCulture = CultureInfo.GetCultureInfo("fr-CA");
            var actual = await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid/", fixture.Item1);
            Check(actual?.Label == fixture.Item3, "wrong label: " + actual);
            Check(actual!.Color == null && actual.Glow == null, "untagged response gained a tag");
            Check(handler.Requested!.AbsolutePath == "/api/players/" + fixture.Item1, "wrong player lookup");
            ++count;
        }
        foreach (var fixture in new[] {
            ("{\"rank\":\"All-Star\"}", "Plc [ALL-STAR 1100]"),
            ("{\"rank\":\"Unranked\"}", "Plc [ELO: 1100]"),
            ("{\"rank\":7}", "Plc [ELO: 1100]"),
            ("{\"placement\":{\"played\":2,\"required\":5}}", "Plc [PLACEMENT 2/5]"),
            ("{\"placement\":{\"played\":5,\"required\":5}}", "Plc [ELO: 1100]"),
            ("{\"placement\":{\"played\":-1,\"required\":5}}", "Plc [ELO: 1100]"),
            ("{\"placement\":\"done\"}", "Plc [ELO: 1100]") })
        {
            using var handler = new Handler { Body = "{\"username\":\"Plc\",\"rating\":1100," + fixture.Item1.TrimStart('{') };
            using var http = new HttpClient(handler);
            var actual = await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "Plc");
            Check(actual?.Label == fixture.Item2, "wrong placement label: " + actual?.Label);
            ++count;
        }
        foreach (var fixture in new[] {
            ("{\"color\":16730184,\"glow\":16718362}", (int?)16730184, (int?)16718362),
            ("{\"color\":14259034,\"glow\":null}", 14259034, null),
            ("{\"color\":14259034}", 14259034, null),
            ("{\"color\":16777216,\"glow\":1}", null, null),
            ("{\"color\":-1}", null, null),
            ("{\"color\":\"red\"}", null, null),
            ("{\"glow\":16718362}", null, null),
            ("{\"color\":255,\"glow\":16777216}", 255, null),
            ("\"dev\"", null, null) })
        {
            using var handler = new Handler { Body = "{\"username\":\"Dev1\",\"rating\":1600,\"tag\":" + fixture.Item1 + "}" };
            using var http = new HttpClient(handler);
            var actual = await RankedPlayerDisplay.FetchAsync(http, "https://ratings.example.invalid", "Dev1");
            Check(actual?.Label == "Dev1 [ELO: 1600]", "tag changed the label");
            Check(actual!.Color == fixture.Item2 && actual.Glow == fixture.Item3, "wrong tag for " + fixture.Item1);
            var published = new SortedDictionary<string, string>();
            actual.ApplyTo(published);
            Check(published.ContainsKey(RankedPlayerDisplay.ColorAttribute) == (fixture.Item2 != null) &&
                  published.ContainsKey(RankedPlayerDisplay.GlowAttribute) == (fixture.Item3 != null),
                  "published tag attributes mismatch");
            if (fixture.Item3 != null)
                Check(published[RankedPlayerDisplay.GlowAttribute] == "16718362", "glow must be decimal text");
            ++count;
        }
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
        foreach (var fixture in new[] {
            ("{\"player\":\"A\",\"wins\":7,\"losses\":4,\"draws\":0}", " H2H 7-4"),
            ("{\"player\":\"a\",\"wins\":1,\"losses\":1,\"draws\":2}", " H2H 1-1-2"),
            ("{\"player\":\"A\",\"wins\":0,\"losses\":0,\"draws\":0}", ""),
            ("{\"player\":\"B\",\"wins\":7,\"losses\":4,\"draws\":0}", null),
            ("{\"player\":\"A\",\"wins\":-1,\"losses\":4,\"draws\":0}", null),
            ("{\"player\":\"A\",\"wins\":\"7\",\"losses\":4,\"draws\":0}", null) })
        {
            using var handler = new Handler { Body = fixture.Item1 };
            using var http = new HttpClient(handler);
            var record = await RankedPlayerDisplay.FetchHeadToHeadAsync(http, "https://ratings.example.invalid", "A", "B");
            Check(record?.Suffix == fixture.Item2, "wrong head-to-head for " + fixture.Item1);
            if (fixture.Item2 != null)
                Check(handler.Requested!.AbsolutePath == "/api/players/A/vs/B", "wrong head-to-head lookup");
            ++count;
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
