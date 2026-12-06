#nullable enable
using System.Collections.Concurrent;

namespace Zamboni3;

// Off: game reports count as they always did. Log: they still do, and what Enforce would refuse
// is logged. Enforce: what ReportTrust describes.
public enum ReportTrustMode { Off, Log, Enforce }

// Trust in game reports (security fix 4, documentation/archive/netcode-plan-detail.md 7.5). Every player's game
// reports every player's line, keyed by account id, and anyone signed in can send a report for
// any game id. So a report counts only from a participant of its game, and only for its own
// line; an EASHL club game's result counts once a player of each club reported the same one.
public static class ReportTrust
{
    private static readonly TimeSpan Keep = TimeSpan.FromHours(1);
    private static readonly ConcurrentDictionary<ulong, (DateTime Seen, HashSet<long> Players)> Rosters = new();
    private static readonly ConcurrentDictionary<ulong, (DateTime Seen, Dictionary<uint, HashSet<string>> Claims)> Clubs = new();

    public enum Agreement { Waiting, Agreed, Disagreed }

    // A player joined the game: they stay a participant after they leave it.
    public static void Note(ulong gameId, long player) => IsParticipant(gameId, new[] { player }, player);

    // Whether the reporter played in the game: in it now, or at an earlier report of it (players
    // leave as it ends, and a game whose host left is gone). Null: the game is gone and no
    // earlier report saw it, so nobody can be checked.
    public static bool? IsParticipant(ulong gameId, IEnumerable<long>? players, long reporter)
    {
        Prune(Rosters, r => r.Seen);
        if (players == null)
            return Rosters.TryGetValue(gameId, out var known) ? Locked(known.Players, p => p.Contains(reporter)) : null;
        // Seen is refreshed: a roster is kept an hour after the game was last seen, not after its
        // first join (a long lobby or match lost it, and its reports then came from an unknown game).
        var roster = Rosters.AddOrUpdate(gameId, _ => (DateTime.UtcNow, new HashSet<long>(players)),
            (_, r) => { Locked(r.Players, p => { p.UnionWith(players); return true; }); return (DateTime.UtcNow, r.Players); });
        return Locked(roster.Players, p => p.Contains(reporter));
    }

    // Everyone who joined the game (null: a game this server does not know): who a game's
    // result may name, whatever ids its reports carry.
    public static long[]? Players(ulong gameId) =>
        Rosters.TryGetValue(gameId, out var r) ? Locked(r.Players, p => p.ToArray()) : null;

    // One club's report of a club game's result (claim: the result, the same text from every
    // copy of an honest game). Agreed once the other club reported the same.
    public static Agreement ClubClaim(ulong gameId, uint club, string claim)
    {
        Prune(Clubs, c => c.Seen);
        var claims = Clubs.GetOrAdd(gameId, _ => (DateTime.UtcNow, new Dictionary<uint, HashSet<string>>())).Claims;
        lock (claims)
        {
            if (!claims.TryGetValue(club, out var own)) claims[club] = own = new HashSet<string>();
            own.Add(claim);
            var others = claims.Where(c => c.Key != club).ToList();
            if (others.Any(c => c.Value.Contains(claim))) return Agreement.Agreed;
            return others.Count > 0 ? Agreement.Disagreed : Agreement.Waiting;
        }
    }

    // A report's mode for the logs, from its report type.
    public static string ModeName(string gameTypeName, bool eashl) => eashl ? "EASHL" : gameTypeName switch
    {
        "gameType1" => "Versus",
        "gameType2" => "Shootout",
        "gameType3" => "Team Play",
        "gameType6" => "HUT",
        _ => gameTypeName
    };

    private static T Locked<T>(HashSet<long> set, Func<HashSet<long>, T> read)
    {
        lock (set) return read(set);
    }

    private static void Prune<T>(ConcurrentDictionary<ulong, T> games, Func<T, DateTime> seen)
    {
        foreach (var (key, value) in games)
            if (DateTime.UtcNow - seen(value) > Keep) games.TryRemove(key, out _);
    }
}
