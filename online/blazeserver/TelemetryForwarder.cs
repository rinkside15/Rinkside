#nullable enable
using Blaze3SDK.Blaze.GameManager;
using ZamboniDedicated.Telemetry;
using ZProtocol;

namespace Zamboni3;

// Sends telemetry to the match server (TelemetryUploader): the relays' lines (RelayTelemetry) and the
// Blaze server's own game events. Slots only, never names, addresses or account ids.
// On unless Telemetry is false or MatchServerUrl / MatchServerKey are unset.
public static class TelemetryForwarder
{
    public static void Start()
    {
        var config = Program.ZamboniConfig;
        if (!config.Telemetry || string.IsNullOrEmpty(config.MatchServerUrl) || string.IsNullOrEmpty(config.MatchServerKey)) return;
        TelemetrySink.Enabled = true;
        var uploader = new TelemetryUploader(config.MatchServerUrl.TrimEnd('/') + "/api/server/telemetry", config.MatchServerKey,
            Slots.MatchServerHttp(TimeSpan.FromSeconds(5), config.Slot));
        _ = Task.Run(uploader.Run);
    }

    private static void Event(ServerGame game, string evt, int? slot = null, string? reason = null, object? detail = null) =>
        TelemetrySink.Event("blaze", game.ReplicatedGameData.mGameId, evt, slot, reason, detail);

    private static string? Attribute(ServerGame game, string name) =>
        game.ReplicatedGameData.mGameAttribs != null && game.ReplicatedGameData.mGameAttribs.TryGetValue(name, out var value) ? value : null;

    // The game is made: its mode, topology and version. (Blaze sees no player's platform: every
    // copy reports the same Xbox 360 client.)
    public static void Created(ServerGame game, ZamboniTopology topology, bool matchmade) =>
        Event(game, "topology", detail: new
        {
            mode = Attribute(game, "OSDK_gameMode"), topology = topology.ToString(), ranked = ResultForwarder.IsRanked(game),
            eashl = ResultForwarder.IsEashl(game), capacity = game.ReplicatedGameData.mMaxPlayerCapacity, matchmade,
            protocol = game.ReplicatedGameData.mGameProtocolVersionString
        });

    // D3: a player joined, and the slot order of the roster their game was set up with.
    public static void Joined(ServerGame game, byte slot, IEnumerable<ReplicatedGamePlayer> roster)
    {
        Event(game, "join", slot, detail: new { state = game.ReplicatedGameData.mGameState.ToString(), players = game.ReplicatedGamePlayers.Count });
        Event(game, "roster_order", slot, detail: new { slots = roster.Select(p => p.mSlotId).ToArray() });
    }

    public static void Left(ServerGame game, long accountId, PlayerRemovedReason reason) =>
        Event(game, "leave", Slot(game, accountId), reason.ToString());

    // A game sent its report: the reporter's slot and its side (the match server's slot-to-team
    // mapping). The report is the first place Blaze learns a side: slots carry none.
    public static void Reported(ulong gameId, long accountId, string status, string? team)
    {
        if (ServerManager.GetServerGame(gameId) is { } game) Event(game, "end", Slot(game, accountId), "report", new { status, team });
    }

    public static void Ended(ServerGame game) => Event(game, "end");

    private static int? Slot(ServerGame game, long accountId) =>
        game.ReplicatedGamePlayers.TryGetValue(accountId, out var player) ? player.mSlotId : null;
}
