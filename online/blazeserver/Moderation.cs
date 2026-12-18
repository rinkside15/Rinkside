#nullable enable
using System.Collections.Concurrent;
using System.Text.Json;
using NLog;

namespace Zamboni3;

// Admins' bans and chat mutes, as the match server's presence answer names them ("chat_muted",
// "banned": lower-case usernames; Moderation in online/matchserver). A chat-muted or banned
// player's game chat goes to no one (MessagingComponent); the banned are signed out once out
// of a game (Presence.SignOut), and the match server refuses their next sign-in. The lists
// come with every presence answer (at least every 20 s); an answer without them (an older
// match server) mutes nobody.
public static class Moderation
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly TimeSpan NoticeEvery = TimeSpan.FromSeconds(30);
    public const string MutedNotice = "You are muted by an admin: your messages are not sent.";

    private static volatile HashSet<string> _chatMuted = new(StringComparer.OrdinalIgnoreCase);
    private static volatile HashSet<string> _banned = new(StringComparer.OrdinalIgnoreCase);
    private static readonly ConcurrentDictionary<long, DateTime> LastNotice = new();

    public static void Set(string reply)
    {
        _chatMuted = Names(reply, "chat_muted");
        _banned = Names(reply, "banned");
    }

    public static HashSet<string> Names(string reply, string key)
    {
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using var doc = JsonDocument.Parse(reply);
            if (doc.RootElement.ValueKind == JsonValueKind.Object &&
                doc.RootElement.TryGetProperty(key, out var list) && list.ValueKind == JsonValueKind.Array)
                foreach (var item in list.EnumerateArray())
                    if (item.ValueKind == JsonValueKind.String && item.GetString() is { Length: > 0 } name) names.Add(name);
        }
        catch (JsonException) { }
        return names;
    }

    public static bool IsBanned(string? name) => name != null && _banned.Contains(name);
    public static bool IsChatMuted(string? name) => name != null && (_chatMuted.Contains(name) || _banned.Contains(name));

    // A muted player's chat line: true (once per NoticeEvery per player) when they should be
    // told, and logged then (the name only, never the text).
    public static bool ShouldNotify(long account, string name)
    {
        var now = DateTime.UtcNow;
        if (LastNotice.TryGetValue(account, out var last) && now - last < NoticeEvery) return false;
        LastNotice[account] = now;
        Logger.Info($"{name}: game chat not sent, muted by an admin");
        return true;
    }
}
