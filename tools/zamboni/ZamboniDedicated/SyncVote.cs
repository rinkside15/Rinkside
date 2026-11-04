using System.Buffers.Binary;
using NLog;
using ZamboniDedicated.Protocol.Packets.SubPackets;

namespace ZamboniDedicated;

// Who is out of step. Every copy of the game sends sync records in its inputs (an input that
// carries them has bit 0x80 in its third byte and ends with the newest: a tag byte, three
// more, then two big-endian 32-bit values of the game state, the second the game time). The
// vote goes by the game state alone. The tag byte is a frame count of that copy's own
// (sub_83210970 counts the frames it ran in play and records every 10th), not game state: a
// copy that ran one frame more or less (a hitch it caught up from) keeps different tags with
// the same state, and players were dropped with clean connections (live, 2026-10-30: the same
// player three times, 15-40 s in). Of the three bytes after it, the first is a flag and the
// other two are never written (stack left over on that copy). The state is a sum of every
// player's and the puck's position (sub_835443F8): copies that differ there have drifted. The
// game's own check (only on the host copy) rewinds the whole lobby when any copy differs; the
// game (src/online/sync_vote.cpp) leaves that to this vote with three players or more: the
// player whose records disagree with everyone else's is the one out of step.
// Out of step is no longer a kick on sight (2026-11-02): players with clean connections were
// dropped 2-15 s into play, often two or three at once with the same wrong state, and the
// rest of the lobby then often quit. A drifted copy no longer rewinds anyone (the host plays
// on), so the vote now logs when a player goes out of step ("DESYNC ... out of step") and when
// they are back in step ("DESYNC ... back in step"), and drops them only after OutOfStepKickMs
// out of step without a single record back in step. NHL_DEDICATED_DESYNC_KICK_MS sets it
// (0 = never drop, only log).
public sealed class SyncVote
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private const int RecordSize = 12;
    // A record is judged once every player's is in, or after this long with three of them.
    private const int WaitMs = 2000;
    private const int ForgetMs = 10000;
    public static readonly long OutOfStepKickMs =
        long.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_DESYNC_KICK_MS"), out var ms) ? ms : 60000;

    private readonly Dictionary<uint, (long FirstMs, Dictionary<byte, (byte Tag, uint State)> Records)> _byTime = new();
    // Slot -> when its run of out-of-step records began (game time, our clock) and how many.
    private readonly Dictionary<byte, (uint Time, long Ms, int Records)> _outOfStep = new();
    private long _noMajorityLoggedMs = -5000;
    // Telemetry: (slot, null for no majority) and what happened.
    public Action<int?, string>? Changed;

    public static bool HasRecord(PlayerInputSubPacket input) =>
        input.Payload.Length >= 3 + RecordSize && (input.Payload[2] & 0x80) != 0;

    public void Add(byte slot, PlayerInputSubPacket input, long nowMs)
    {
        if (!HasRecord(input)) return;
        var record = input.Payload.AsSpan(input.Payload.Length - RecordSize);
        byte tag = record[0];
        uint state = BinaryPrimitives.ReadUInt32BigEndian(record[4..]);
        uint time = BinaryPrimitives.ReadUInt32BigEndian(record[8..]);
        if (!_byTime.TryGetValue(time, out var entry))
            _byTime[time] = entry = (nowMs, new Dictionary<byte, (byte, uint)>());
        entry.Records[slot] = (tag, state);
    }

    // Judges the records that are complete; returns the players to drop.
    public List<(byte Slot, string Why)> Judge(IReadOnlyCollection<byte> players, long nowMs, Func<byte, string> name)
    {
        var drop = new List<(byte, string)>();
        foreach (var (time, (firstMs, records)) in _byTime.OrderBy(e => e.Key).ToList())
        {
            bool complete = players.All(records.ContainsKey);
            if (!complete && nowMs - firstMs < WaitMs) continue;
            _byTime.Remove(time);
            if (players.Count < 3 || records.Count < 3) continue;

            var groups = records.Where(r => players.Contains(r.Key)).GroupBy(r => r.Value.State).OrderByDescending(g => g.Count()).ToList();
            int voters = groups.Sum(g => g.Count());
            string Slots() => string.Join(" ", records.OrderBy(r => r.Key).Select(r => $"{r.Key}:{r.Value.Tag}/{r.Value.State:X8}"));
            if (groups.Count > 1 && groups[0].Count() * 2 <= voters)
            {
                if (nowMs - _noMajorityLoggedMs < 5000) continue;
                _noMajorityLoggedMs = nowMs;
                Changed?.Invoke(null, "no majority");
                Logger.Warn($"DESYNC no majority at game time {time} ({voters} players; slot tag/state: {Slots()})");
                continue;
            }

            foreach (var slot in groups[0].Select(r => r.Key))
            {
                if (!_outOfStep.Remove(slot, out var run)) continue;
                Changed?.Invoke(slot, "back in step");
                Logger.Warn($"DESYNC {name(slot)} back in step at game time {time} after {run.Records} record(s) " +
                            $"out of step (from game time {run.Time}, {nowMs - run.Ms} ms)");
            }
            foreach (var (slot, _) in groups.Skip(1).SelectMany(g => g))
            {
                if (!_outOfStep.TryGetValue(slot, out var run))
                {
                    run = (time, nowMs, 0);
                    Changed?.Invoke(slot, "out of step");
                    Logger.Warn($"DESYNC {name(slot)} out of step with {groups[0].Count()} of {voters} at game time {time} " +
                                $"(slot tag/state: {Slots()})");
                }
                _outOfStep[slot] = run = (run.Time, run.Ms, run.Records + 1);
                if (OutOfStepKickMs > 0 && nowMs - run.Ms >= OutOfStepKickMs)
                {
                    _outOfStep.Remove(slot);
                    drop.Add((slot, $"its game is out of step with the other {groups[0].Count()} of {voters} " +
                                    $"since game time {run.Time} ({run.Records} records, {nowMs - run.Ms} ms; at game time {time} " +
                                    $"slot tag/state: {Slots()})"));
                }
            }
        }

        foreach (var time in _byTime.Where(e => nowMs - e.Value.FirstMs > ForgetMs).Select(e => e.Key).ToList())
            _byTime.Remove(time);
        return drop;
    }

    public void Forget(byte slot)
    {
        if (_outOfStep.Remove(slot, out var run))
            Logger.Warn($"DESYNC slot {slot} left while out of step (since game time {run.Time}, {run.Records} record(s))");
    }
}
