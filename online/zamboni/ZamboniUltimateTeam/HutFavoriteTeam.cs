using NLog;
using Npgsql;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam;

// EA's HUT: "Starter Pack includes favorite team logo, home/away jerseys". A club owns one
// logo and one pair of jerseys, its owner's favourite team's, and nothing else to wear until
// packs (which leave jerseys and logos out) or nothing else gives more. The game sends the
// favourite with createPack: DCID = Tag | team (online/client/hut/hut_favorite.cpp; team 0-31 as in
// fcc_badges / fcc_kitcards teamid, Anaheim 0, Seattle 30, Vegas 31).
public static class HutFavoriteTeam
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public const uint Tag = 0x7F000000;
    private const int Teams = 32;

    public static bool TryTeam(uint dcid, out int team)
    {
        team = (int)(dcid & 0xFF);
        return (dcid & 0xFFFFFF00) == Tag && team < Teams;
    }

    // Gives the club its favourite team's logo and regular home and away jerseys, made active,
    // unless it already owns a logo (an older client sends no team: nothing is given).
    public static async Task GiveIfNone(long userId, uint dcid)
    {
        if (!TryTeam(dcid, out var team)) return;
        var cards = new List<(uint DbId, CardSubType Type, byte Away, CardState State)>();
        await using (var conn = new NpgsqlConnection(UltimateDatabase.ConnectionString))
        {
            await conn.OpenAsync();
            await using (var owned = new NpgsqlCommand("SELECT 1 FROM hut_cards WHERE user_id = @u AND sub_type = 13 LIMIT 1", conn))
            {
                owned.Parameters.AddWithValue("u", userId);
                if (await owned.ExecuteScalarAsync() != null) return;
            }
            await using var cmd = new NpgsqlCommand(
                "(SELECT carddbid, 13, 0 FROM fcc_badges WHERE teamid = @t ORDER BY carddbid LIMIT 1) " +
                "UNION ALL (SELECT carddbid, 11, 0 FROM fcc_kitcards WHERE teamid = @t AND NOT isaway AND NOT alternative ORDER BY carddbid LIMIT 1) " +
                "UNION ALL (SELECT carddbid, 11, 1 FROM fcc_kitcards WHERE teamid = @t AND isaway AND NOT alternative ORDER BY carddbid LIMIT 1)", conn);
            cmd.Parameters.AddWithValue("t", team);
            await using var reader = await cmd.ExecuteReaderAsync();
            while (await reader.ReadAsync())
            {
                var type = (CardSubType)reader.GetInt32(1);
                var away = (byte)reader.GetInt32(2);
                var state = type == CardSubType.CARDHOUSE_CARD_TYPE_CUSTOM_BADGE ? CardState.CARDHOUSE_CARDSTATE_ACTIVE_BADGE
                    : away == 1 ? CardState.CARDHOUSE_CARDSTATE_ACTIVE_AWAY_KIT : CardState.CARDHOUSE_CARDSTATE_ACTIVE_HOME_KIT;
                cards.Add(((uint)reader.GetInt64(0), type, away, state));
            }
        }
        foreach (var (dbId, type, away, state) in cards)
            await HutCardFactory.GiveKitOrBadge(userId, dbId, type, away, state);
        Logger.Info($"HUT: club {userId} gets favourite team {team}'s logo and jerseys ({string.Join(", ", cards.Select(c => c.DbId))})");
    }
}
