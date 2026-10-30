using System.Buffers.Binary;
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
// player whose records disagree with everyone else's is the one to drop.
public sealed class SyncVote
{
    private const int RecordSize = 12;
    // A record is judged once every player's is in, or after this long with three of them.
    private const int WaitMs = 2000;
    private const int ForgetMs = 10000;
    // Out of step this many records in a row = drop them (a copy that drifted stays drifted:
    // every later record of it differs).
    private const int StrikesToKick = 2;

    private readonly Dictionary<uint, (long FirstMs, Dictionary<byte, (byte Tag, uint State)> Records)> _byTime = new();
    private readonly Dictionary<byte, int> _strikes = new();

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
    public List<(byte Slot, string Why)> Judge(IReadOnlyCollection<byte> players, long nowMs)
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
            if (groups.Count == 1 || groups[0].Count() * 2 <= voters)
            {
                if (groups.Count == 1) foreach (var slot in records.Keys) _strikes.Remove(slot);
                continue;
            }

            foreach (var slot in groups[0].Select(r => r.Key)) _strikes.Remove(slot);
            foreach (var (slot, _) in groups.Skip(1).SelectMany(g => g))
            {
                int strikes = _strikes[slot] = _strikes.GetValueOrDefault(slot) + 1;
                if (strikes == StrikesToKick)
                    drop.Add((slot, $"its game is out of step with the other {groups[0].Count()} of {voters} " +
                                    $"(sync record at game time {time}, {strikes} in a row; slot tag/state: " +
                                    string.Join(" ", records.OrderBy(r => r.Key).Select(r => $"{r.Key}:{r.Value.Tag}/{r.Value.State:X8}")) + ")"));
            }
        }

        foreach (var time in _byTime.Where(e => nowMs - e.Value.FirstMs > ForgetMs).Select(e => e.Key).ToList())
            _byTime.Remove(time);
        return drop;
    }

    public void Forget(byte slot) => _strikes.Remove(slot);
}
