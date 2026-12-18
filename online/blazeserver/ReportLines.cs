#nullable enable
namespace Zamboni3;

// One game's player lines as its reports gave them (ResultForwarder). Under Enforce a player's
// line counts from their own game's report only; the others' copies are kept aside.
public sealed class ReportLines
{
    public record Line(string Name, int Score, bool Home);

    public readonly Dictionary<ulong, Line> Players = new();
    // Lines seen in another player's report, under Enforce (not counted unless FillFromForeign is called).
    public readonly Dictionary<ulong, Line> Foreign = new();
    public readonly HashSet<ulong> OwnLines = new();

    // The lines that say their player quit or dropped. Under Enforce only the reporter's own
    // line may: otherwise any player could end the game for the opponent.
    public static IEnumerable<ulong> Leavers(IEnumerable<(ulong Id, bool Left)> lines, long reporter, bool enforce) =>
        lines.Where(l => l.Left && (!enforce || (long)l.Id == reporter)).Select(l => l.Id);

    // True when the reporter's game lost its link to the other player: its report marks another
    // line DISC and its own line not QUIT. A Versus link that drops for both games at once
    // (each game marks the other DISC) is nobody's quit, whoever's game told the server first.
    public static bool LostLink(IEnumerable<(ulong Id, bool Disc, bool Quit)> lines, long reporter) =>
        lines.Any(l => (long)l.Id != reporter && l.Disc) &&
        !lines.Any(l => (long)l.Id == reporter && l.Quit);

    // The reporter's side ("home" or "away") from its own line, for telemetry's slot-to-team
    // mapping. Only the own line: the others' copies may be partial.
    public static string? Side(IEnumerable<(ulong Id, bool Home)> lines, long reporter) =>
        lines.Where(l => (long)l.Id == reporter).Select(l => l.Home ? "home" : "away").FirstOrDefault();

    // True when an earlier copy of this player's line has another score or side.
    public bool Add(ulong id, Line line, bool own, bool enforce)
    {
        var known = Players.GetValueOrDefault(id) ?? Foreign.GetValueOrDefault(id);
        var differs = known != null && (known.Score, known.Home) != (line.Score, line.Home);
        if (own) OwnLines.Add(id);
        (own || !enforce ? Players : Foreign)[id] = line;
        return differs;
    }

    // The lines whose own report never came, taken from the other player's report.
    public void FillFromForeign()
    {
        foreach (var (id, line) in Foreign) Players.TryAdd(id, line);
    }

    public (Line Home, Line Away)? Result()
    {
        if (Players.Count < 2) return null;
        var home = Players.Values.FirstOrDefault(p => p.Home);
        var away = Players.Values.FirstOrDefault(p => !p.Home);
        return home == null || away == null ? null : (home, away);
    }
}
