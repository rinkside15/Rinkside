#nullable enable
using System.Net;
using System.Text.Json;
using Blaze3SDK;
using BlazeCommon;
using NLog;

namespace Zamboni3;

// Blue/green slots (ZamboniConfig.Slot): two Blaze processes on one host, each in its own
// folder. The redirector sends new sign-ins to the active one; the other drains: it starts no
// new game, keeps the running ones, and exits once they and their relays are gone. Players whose
// game is not the newest release (the match server's presence answer) start no new game either.
public static class Slots
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public const string UpdateMessage = "Update ready: finish your match, then restart RinkSide";

    private static volatile bool _draining;
    public static bool Draining => _draining;
    private static DateTime _drainSince;
    private static HashSet<string> _waiting = new();
    private static volatile HashSet<string> _outdated = new(StringComparer.OrdinalIgnoreCase);

    // Relays alive in this process (the in-process game server provider sets it).
    public static Func<int> RelaysAlive = () => 0;
    // The searches waiting when draining starts (GameManager ends them).
    public static event Action? DrainStarted;

    // A client for the match server: it tells which slot is calling (X-Blaze-Slot).
    public static HttpClient MatchServerHttp(TimeSpan timeout, string? slot)
    {
        var http = new HttpClient { Timeout = timeout };
        if (!string.IsNullOrEmpty(slot))http.DefaultRequestHeaders.Add("X-Blaze-Slot", slot);
        return http;
    }

    // RedirectTargetFile's text: the active slot's core port, or ip:port. Null when it is neither.
    public static (string? Ip, ushort Port)? ParseTarget(string text)
    {
        text = text.Trim();
        var colon = text.LastIndexOf(':');
        string? ip = colon < 0 ? null : text[..colon];
        if (!ushort.TryParse(colon < 0 ? text : text[(colon + 1)..], out var port) || port == 0) return null;
        if (ip != null && !IPAddress.TryParse(ip, out _)) return null;
        return (ip, port);
    }

    // Read on every redirect, so switching slots needs no restart; null: this server's own address.
    public static (string? Ip, ushort Port)? RedirectTarget(string file)
    {
        if (string.IsNullOrEmpty(file)) return null;
        try
        {
            if (ParseTarget(File.ReadAllText(file)) is { } target) return target;
            Logger.Warn($"redirect: {file} names no port; answering with this server's own");
        }
        catch (Exception e)
        {
            Logger.Warn($"redirect: {file} unreadable ({e.Message}); answering with this server's own");
        }
        return null;
    }

    // The presence answer's "outdated" names. Anything but a list of names: nobody.
    public static void SetOutdated(string reply)
    {
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try
        {
            using var doc = JsonDocument.Parse(reply);
            if (doc.RootElement.ValueKind == JsonValueKind.Object &&
                doc.RootElement.TryGetProperty("outdated", out var list) && list.ValueKind == JsonValueKind.Array)
                foreach (var item in list.EnumerateArray())
                    if (item.ValueKind == JsonValueKind.String && item.GetString() is { Length: > 0 } name) names.Add(name);
        }
        catch (JsonException) { }
        _outdated = names;
    }

    public static bool IsOutdated(string? name) => name != null && _outdated.Contains(name);

    // createGame, joinGame, matchmaking: refused while draining or for an outdated game. The
    // error carries no text: the ticker (TickerComponent) and the match server's corner notice
    // say UpdateMessage.
    public static void RefuseNewGame(string? name, string rpc)
    {
        var why = _draining ? "draining" : IsOutdated(name) ? "outdated" : null;
        if (why == null) return;
        Logger.Info($"{name}: {rpc} refused ({why})");
        throw new BlazeRpcException(Blaze3RpcError.GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH);
    }

    // One look at the drain file. Returns why to exit, else null. Removing the file stops draining.
    public static string? Tick(DateTime now, bool drainFileExists, int maxMinutes, IReadOnlyCollection<string> waitingFor)
    {
        if (!_draining)
        {
            if (!drainFileExists) return null;
            _draining = true;
            _drainSince = now;
            _waiting = new HashSet<string>();
            Logger.Warn($"drain: started; no new games, {waitingFor.Count} to wait for, at most {maxMinutes} min");
            try { DrainStarted?.Invoke(); }
            catch (Exception e) { Logger.Warn($"drain: searches not ended: {e.Message}"); }
        }
        else if (!drainFileExists)
        {
            _draining = false;
            Logger.Warn("drain: stopped, the drain file is gone; new games allowed again");
            return null;
        }
        foreach (var item in waitingFor.Where(w => !_waiting.Contains(w))) Logger.Info($"drain: waiting for {item}");
        foreach (var item in _waiting.Where(w => !waitingFor.Contains(w))) Logger.Info($"drain: {item} done");
        _waiting = waitingFor.ToHashSet();
        if (waitingFor.Count == 0) return "nothing left in progress";
        if (now - _drainSince >= TimeSpan.FromMinutes(maxMinutes))
            return $"DrainMaxMinutes ({maxMinutes}) passed with {waitingFor.Count} still going: {string.Join(", ", waitingFor)}";
        return null;
    }

    // Every game here (lobby, in progress or finishing), every relay, every result not yet sent.
    private static List<string> WaitingFor()
    {
        var list = ServerManager.GetServerGames().Values
            .Select(g => $"game {g.ReplicatedGameData.mGameId} ({g.ReplicatedGameData.mGameState})").ToList();
        if (RelaysAlive() is > 0 and var relays) list.Add($"{relays} relay(s)");
        if (ResultQueue.Waiting > 0) list.Add($"{ResultQueue.Waiting} result post(s)");
        return list;
    }

    // Checks the drain file about once a second; exits 0 (systemd does not restart it).
    public static void WatchDrain(string file, int maxMinutes)
    {
        var timer = new System.Timers.Timer(1000) { AutoReset = false };
        timer.Elapsed += (_, _) =>
        {
            try
            {
                if (Tick(DateTime.UtcNow, File.Exists(file), maxMinutes, WaitingFor()) is { } reason)
                {
                    Logger.Warn($"drain: exiting: {reason}");
                    LogManager.Shutdown();
                    Environment.Exit(0);
                }
            }
            catch (Exception e)
            {
                Logger.Warn($"drain: check failed: {e.Message}");
            }
            timer.Start();
        };
        timer.Start();
    }
}
