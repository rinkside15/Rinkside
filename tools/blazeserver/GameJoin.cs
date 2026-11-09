#nullable enable
using System.Collections.Concurrent;

namespace Zamboni3;

// A join puts the player among a game's members, in its session game list and in its roster
// before the game server reserves the player's slot (which reads the slot from the roster).
// When the join fails after that (no free slot, the game server refusing: GAME_FULL), rollBack
// takes out what this join added; the player used to stay half in the game. A player who was
// already in the game keeps their place. When the failed join leaves the game with no members,
// onEmpty tears the game down (nothing else would ever remove it).
public static class GameJoin
{
    public static async Task AddAsync<TPlayer, TEntry>(ConcurrentDictionary<long, TPlayer> players,
        ConcurrentDictionary<long, TEntry> roster, long id, TPlayer player, Action<bool> listed,
        Func<TEntry> entry, Func<Task> reserve, bool rollBack, Action? onEmpty = null)
    {
        var addedPlayer = players.TryAdd(id, player);
        listed(true);
        var addedEntry = false;
        try
        {
            // The slot is picked (entry) and taken in one step: two players joining at once both got
            // the first free slot, and a dedicated server keeps one player per slot, so the second
            // never connected and the game reported "connection lost" for everyone (master #110).
            lock (roster) addedEntry = roster.TryAdd(id, entry());
            await reserve();
        }
        catch when (rollBack)
        {
            if (addedEntry) roster.TryRemove(id, out _);
            if (addedPlayer)
            {
                players.TryRemove(id, out _);
                listed(false);
                if (players.IsEmpty) onEmpty?.Invoke();
            }
            throw;
        }
    }
}
