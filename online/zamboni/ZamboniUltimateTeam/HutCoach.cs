using System.Collections.Concurrent;
using NLog;
using Npgsql;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam;

// A club's head coach (its active squad's manager card) boosts every one of its players: NHL
// Legacy shows a coach card but never applies it. fcc_headcoachcards.amount packs ten 3-bit
// boosts, the skater categories (skating, shooting, hands, checking, defence) then the goalie
// ones (high, low, quickness, positioning, rebound control); the coach adds them to each
// player card's training (TRNG) as the server sends it, so the card shows them and the game
// plays with them (online/client/hut/hut_boosts.cpp). The training stored with a card stays its own:
// HutCardFactory.CreateOrUpdateCard never writes list_training_cards back.
public static class HutCoach
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private const int Values = 10;
    private static readonly ConcurrentDictionary<long, int[]> Boosts = new();

    // Reads the club's coach again: after a sign-in load or a squad change.
    public static async Task Refresh(long userId)
    {
        await using var conn = new NpgsqlConnection(UltimateDatabase.ConnectionString);
        await conn.OpenAsync();
        await using var cmd = new NpgsqlCommand(
            "SELECT c.amount FROM hut_squad_info s JOIN hut_cards h ON h.card_id = s.manager AND h.user_id = s.user_id " +
            "JOIN fcc_headcoachcards c ON c.carddbid = h.db_id WHERE s.user_id = @u AND s.active LIMIT 1", conn);
        cmd.Parameters.AddWithValue("u", userId);
        var amount = await cmd.ExecuteScalarAsync() is int a ? a : 0;
        Boosts[userId] = Decode(amount);
        Logger.Debug($"HUT coach of {userId}: {amount} -> {string.Join(',', Boosts[userId])}");
    }

    public static int[] Decode(int amount) =>
        Enumerable.Range(0, Values).Select(i => (amount >> (3 * i)) & 7).ToArray();

    // A player card as sent: its own training plus its club's coach.
    public static void AddTo(ref CardData card, long userId)
    {
        if (card.mCardSubTypeId > CardSubType.CARDHOUSE_CARD_TYPE_PLAYER_GK) return;
        if (!Boosts.TryGetValue(userId, out var coach) || coach.All(v => v == 0)) return;
        var offset = card.mCardSubTypeId == CardSubType.CARDHOUSE_CARD_TYPE_PLAYER_GK ? HutHelper.TrainingSlots : 0;
        var own = card.mListTrainingCards ?? new List<int>();
        card.mListTrainingCards = Enumerable.Range(0, HutHelper.TrainingSlots)
            .Select(i => (i < own.Count ? own[i] : 0) + coach[offset + i]).ToList();
    }
}
