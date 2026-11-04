#nullable enable
using System.Collections.Concurrent;

namespace Zamboni3;

// Matches whose game server failed while Blaze stayed up: a relay that ended abnormally, or
// a node (its host) lost (plan 7.6 rule 1). Such a match is void: no forfeit, no result, no
// rating change, and a forfeit already waiting to be decided is cancelled. Keyed by the
// game's UUID, which is also its match id at the match server.
public sealed class ServerFailures
{
    private sealed record Entry(TaskCompletionSource Failed, DateTime Since);

    private readonly ConcurrentDictionary<Guid, Entry> _matches = new();
    private static readonly TimeSpan Keep = TimeSpan.FromHours(1);

    private Entry Get(Guid match)
    {
        foreach (var (key, old) in _matches)
            if (DateTime.UtcNow - old.Since > Keep) _matches.TryRemove(key, out _);
        return _matches.GetOrAdd(match, _ => new Entry(new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously), DateTime.UtcNow));
    }

    // True the first time a match fails.
    public bool Fail(Guid match) => Get(match).Failed.TrySetResult();

    public bool Failed(Guid match) => _matches.TryGetValue(match, out var e) && e.Failed.Task.IsCompleted;

    public bool Failed(string matchId) => Guid.TryParse(matchId, out var match) && Failed(match);

    // Waits out a forfeit's grace period. False as soon as the match fails, before or during
    // the wait: the forfeit is cancelled.
    public async Task<bool> ForfeitStands(string matchId, TimeSpan wait)
    {
        if (!Guid.TryParse(matchId, out var match))
        {
            await Task.Delay(wait);
            return true;
        }
        var failed = Get(match).Failed.Task;
        return await Task.WhenAny(failed, Task.Delay(wait)) != failed;
    }

    // A result is ready to post. True when the match failed: it is marked sent so a late report
    // posts nothing either.
    public bool VoidResult(string matchId, ref bool sent)
    {
        if (!Failed(matchId)) return false;
        sent = true;
        return true;
    }

    // ForfeitStands, running onVoid when the forfeit is cancelled. True when it was.
    public async Task<bool> CancelForfeit(string matchId, TimeSpan wait, Action onVoid)
    {
        if (await ForfeitStands(matchId, wait)) return false;
        onVoid();
        return true;
    }
}
