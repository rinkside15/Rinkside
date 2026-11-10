using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;
using Zamboni3;

// ReportTrust (who may report a game, club games' agreement) and ResultQueue (result posts
// retried with one Idempotency-Key, kept on disk while the match server is down).
internal static class ResultTrustTests
{
    private sealed class Handler : HttpMessageHandler
    {
        public readonly Queue<object> Answers = new();  // HttpStatusCode, or an Exception to throw
        public readonly List<(string Path, string Key, string Body)> Seen = new();
        protected override async Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            var body = await request.Content!.ReadAsStringAsync(token);
            lock (Seen) Seen.Add((request.RequestUri!.AbsolutePath, request.Headers.GetValues("Idempotency-Key").Single(), body));
            var answer = Answers.Count > 0 ? Answers.Dequeue() : HttpStatusCode.OK;
            if (answer is Exception e) throw e;
            return new HttpResponseMessage((HttpStatusCode)answer) { Content = new StringContent("{\"status\":\"confirmed\"}") };
        }
    }

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    private static ResultQueue Queue(Handler handler, bool retry, string folder) =>
        new(new HttpClient(handler), "http://192.0.2.1:8080/", "test-key", retry, folder, _ => { }, _ => { })
        {
            FirstDelay = TimeSpan.FromMilliseconds(10), MaxDelay = TimeSpan.FromMilliseconds(40)
        };

    public static async Task Main()
    {
        // Participants: in the game now, or seen at an earlier report of it.
        Check(ReportTrust.IsParticipant(1, new long[] { 10, 11 }, 10) == true, "a player in the game is a participant");
        Check(ReportTrust.IsParticipant(1, new long[] { 11 }, 99) == false, "a stranger is not");
        Check(ReportTrust.IsParticipant(1, null, 10) == true, "a player who left is still one after the game ends");
        Check(ReportTrust.IsParticipant(1, null, 99) == false, "a stranger is not, after the game ends");
        Check(ReportTrust.IsParticipant(2, null, 10) == null, "a game gone before any report is unknown");

        ReportTrust.Note(3, 20);
        Check(ReportTrust.IsParticipant(3, null, 20) == true, "a player noted at joining is a participant before any report");

        // Quit flags: under Enforce only the reporter's own line may end the game.
        var flags = new (ulong, bool)[] { (10, false), (11, true) };
        Check(ReportLines.Leavers(flags, 10, true).Count() == 0, "enforce: a flag on the opponent's line is ignored");
        Check(ReportLines.Leavers(flags, 11, true).Single() == 11, "enforce: a player's own flag counts");
        Check(ReportLines.Leavers(flags, 10, false).Single() == 11, "log: any line's flag counts, as before");

        // A link lost for both games (game 2839): each game marks the other DISC, nobody quit.
        var host = new (ulong, bool, bool)[] { (10, false, false), (11, true, false) };
        var guest = new (ulong, bool, bool)[] { (10, true, false), (11, false, false) };
        Check(ReportLines.LostLink(host, 10) && ReportLines.LostLink(guest, 11), "each game lost the link to the other");
        Check(!ReportLines.LostLink(new (ulong, bool, bool)[] { (10, false, false), (11, false, true) }, 10),
              "an opponent who quit from the menu is no lost link");
        Check(!ReportLines.LostLink(new (ulong, bool, bool)[] { (10, true, false), (11, false, true) }, 11),
              "a player whose own line says QUIT did quit");
        Check(!ReportLines.LostLink(new (ulong, bool, bool)[] { (10, false, false), (11, false, false) }, 10),
              "a finished game without flags is no lost link");

        // Telemetry's slot-to-team mapping: the side of the reporter's own line, never another's.
        var sides = new (ulong, bool)[] { (10, true), (11, false) };
        Check(ReportLines.Side(sides, 10) == "home" && ReportLines.Side(sides, 11) == "away", "the reporter's own side");
        Check(ReportLines.Side(sides, 99) == null, "no side for a reporter without a line");

        // Lines: own lines count; the opponent's copy of the other line waits aside.
        var lines = new ReportLines();
        Check(!lines.Add(10, new("a", 3, true), true, true), "first line");
        Check(!lines.Add(11, new("b", 1, false), false, true), "foreign line is kept aside");
        Check(lines.Result() == null && lines.Foreign.Count == 1, "one own line alone is no result");
        Check(lines.Add(11, new("b", 2, false), false, true), "enforce still sees a disagreeing copy");
        lines.FillFromForeign();
        var (home, away) = lines.Result()!.Value;
        Check(home.Name == "a" && away.Name == "b" && away.Score == 2, "the grace fallback completes from the opponent's copy");
        Check(lines.OwnLines.Count == 1, "only the reporter's line is marked own");

        // Club games: the result counts once both clubs reported the same one.
        Check(ReportTrust.ClubClaim(5, 1, "1:3|2:1") == ReportTrust.Agreement.Waiting, "one club alone waits");
        Check(ReportTrust.ClubClaim(5, 1, "1:3|2:1") == ReportTrust.Agreement.Waiting, "a second report of the same club still waits");
        Check(ReportTrust.ClubClaim(5, 2, "1:3|2:1") == ReportTrust.Agreement.Agreed, "the other club agreeing counts");
        Check(ReportTrust.ClubClaim(6, 1, "1:3|2:1") == ReportTrust.Agreement.Waiting, "a new game waits");
        Check(ReportTrust.ClubClaim(6, 2, "1:0|2:5") == ReportTrust.Agreement.Disagreed, "different results disagree");
        Check(ReportTrust.ClubClaim(6, 2, "1:3|2:1") == ReportTrust.Agreement.Agreed, "a later agreeing report counts");
        Check(ReportTrust.ModeName("gameType1", false) == "Versus" && ReportTrust.ModeName("gameType5", true) == "EASHL", "mode names");

        var folder = Path.Combine(Path.GetTempPath(), "rinkside-result-queue-" + Guid.NewGuid().ToString("N"));
        try
        {
            // Down, then a server error, then answered: three sends with the same key, then the file goes.
            var handler = new Handler();
            handler.Answers.Enqueue(new HttpRequestException("connection refused"));
            handler.Answers.Enqueue(HttpStatusCode.ServiceUnavailable);
            var sent = Queue(handler, true, folder).Post("/api/server/results", "uuid-1", "{\"match_id\":\"uuid-1\"}");
            Check(Directory.GetFiles(folder, "*.json").Length == 1, "a waiting post is on disk");
            await sent.WaitAsync(TimeSpan.FromSeconds(10));
            Check(handler.Seen.Count == 3, $"sent until answered ({handler.Seen.Count})");
            Check(handler.Seen.All(s => s == ("/api/server/results", "uuid-1", "{\"match_id\":\"uuid-1\"}")),
                  "every send has the same path, key and body");
            Check(Directory.GetFiles(folder).Length == 0, "an answered post leaves the disk");

            // A refusal is an answer: sending it again would change nothing.
            handler = new Handler();
            handler.Answers.Enqueue(HttpStatusCode.Forbidden);
            await Queue(handler, true, folder).Post("/api/server/forfeit", "uuid-2", "{}").WaitAsync(TimeSpan.FromSeconds(10));
            Check(handler.Seen.Count == 1 && Directory.GetFiles(folder).Length == 0, "a refused post is not retried");

            // Retries off: sent once, nothing on disk, as before.
            handler = new Handler();
            handler.Answers.Enqueue(HttpStatusCode.InternalServerError);
            await Queue(handler, false, folder).Post("/api/server/results", "uuid-3", "{}").WaitAsync(TimeSpan.FromSeconds(10));
            Check(handler.Seen.Count == 1 && Directory.GetFiles(folder).Length == 0, "retries off sends once");

            // A post left waiting by an earlier run goes out after a restart.
            var file = Path.Combine(folder, "api-server-club-game-uuid-4.json");
            File.WriteAllText(file, "{\"Path\":\"/api/server/club-game\",\"Key\":\"uuid-4\",\"Body\":\"{}\"}");
            handler = new Handler();
            Queue(handler, true, folder).Resume();
            for (var i = 0; i < 500 && File.Exists(file); i++) await Task.Delay(10);
            Check(handler.Seen.SequenceEqual(new[] { ("/api/server/club-game", "uuid-4", "{}") }), "a queued post is resent");
            Check(!File.Exists(file), "a resent post leaves the disk");
        }
        finally
        {
            if (Directory.Exists(folder)) Directory.Delete(folder, true);
        }
        Console.WriteLine("result trust tests passed");
    }
}
