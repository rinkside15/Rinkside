#nullable enable
using System.Collections.Concurrent;
using ZamboniDedicated;

namespace Zamboni3;

// A pass for one observer (a hidden copy that plays a relay-hosted match from the relay's input
// stream; docs/netcode-research/observer-spec.md, section 4). Its name signs in once.
public sealed class ObserverTicket(string name, string token, ulong gameId, DateTimeOffset expires)
{
    public string Name { get; } = name;
    public string Token { get; } = token;
    public ulong GameId { get; } = gameId;
    public DateTimeOffset Expires { get; } = expires;
    public bool Used { get; set; }
}

public static class Observers
{
    public static readonly TimeSpan Lifetime = TimeSpan.FromHours(6);
    private static readonly ConcurrentDictionary<string, ObserverTicket> Tickets = new(StringComparer.OrdinalIgnoreCase);
    private static int _next;

    // A new name and the token the relay of gameId takes (ObserverToken, the shared key).
    public static ObserverTicket Mint(string key, ulong gameId, DateTimeOffset now)
    {
        var name = "@Observer" + Interlocked.Increment(ref _next);
        var expires = now + Lifetime;
        var ticket = new ObserverTicket(name, ObserverToken.Make(key, gameId, expires.ToUnixTimeSeconds(), name), gameId, expires);
        foreach (var old in Tickets.Values.Where(t => t.Expires <= now).ToList()) Tickets.TryRemove(old.Name, out _);
        Tickets[name] = ticket;
        return ticket;
    }

    // The ticket of a pending, unused, unexpired name, now used; else null.
    public static ObserverTicket? TryLogin(string name, DateTimeOffset now)
    {
        if (!Tickets.TryGetValue(name, out var ticket) || ticket.Expires <= now) return null;
        lock (ticket)
        {
            if (ticket.Used) return null;
            ticket.Used = true;
        }
        return ticket;
    }

    // The roster an observer's NotifyGameSetup carries: the players by slot, then its own entry.
    public static List<T> Roster<T>(IEnumerable<T> players, Func<T, int> slot, T observer) =>
        players.OrderBy(slot).Append(observer).ToList();
}
