using Npgsql;
using NLog;

namespace ZamboniUltimateTeam;

// The daily reward (the HUT hub's "HUT REWARDS" popup: login's DLRW and COND, getDailyRewardsInfo 817): coins
// for the first HUT login of each UTC day, more for each day in a row, back to day 1 after day 7 or a
// missed day. The claim is one compare-and-swap on the club's row (hut_tournaments, tournament_type
// Row: "<day>:<streak>"), so a day pays once however many logins come; the day is taken and its
// coins paid in one transaction, so a day is never used up unpaid. Days are UTC days since 1970
// from the server's clock. The Rust server's hut/daily.rs is the same.
public static class HutDailyReward
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public const int Row = 11;

    // Coins for day 1 ... 7 of a streak: about one and a half games a week in all.
    public static readonly int[] Coins = [250, 300, 400, 500, 600, 750, 1000];

    private static (long Day, int Streak)? Parse(string? s)
    {
        var parts = s?.Split(':');
        return parts is { Length: 2 } && long.TryParse(parts[0], out var d) && int.TryParse(parts[1], out var k) ? (d, k) : null;
    }

    // Today's reward, paid if it was not yet: the streak's day (1-7), and whether this call paid it. A
    // new club's coin row is made first: the login may come before the getDeckInfo that makes it, and
    // day 1 was used up with nothing paid.
    public static async Task<(int Streak, bool Paid)> Claim(long userId)
    {
        await HutManager.GetOrCreateGeneralInfo(userId);
        var today = (long)UltimateTeam.TimeNowSeconds() / 86_400;
        await using var conn = new NpgsqlConnection(UltimateDatabase.ConnectionString);
        await conn.OpenAsync();
        string? old;
        await using (var read = new NpgsqlCommand(
                         "SELECT convert_from(tournament_data, 'UTF8') FROM hut_tournaments WHERE user_id = @u AND tournament_type = @t", conn))
        {
            read.Parameters.AddWithValue("u", userId);
            read.Parameters.AddWithValue("t", Row);
            old = await read.ExecuteScalarAsync() as string;
        }
        var last = Parse(old);
        if (last is { } l && l.Day == today) return (Math.Clamp(l.Streak, 1, Coins.Length), false);
        var streak = last is { } p && p.Day == today - 1 && p.Streak < Coins.Length ? p.Streak + 1 : 1;
        var value = $"{today}:{streak}";
        // Only if the row is still what was read: a second login the same day pays nothing.
        var sql = old != null
            ? "UPDATE hut_tournaments SET tournament_data = convert_to(@v, 'UTF8') WHERE user_id = @u AND tournament_type = @t AND convert_from(tournament_data, 'UTF8') = @o RETURNING 1"
            : "INSERT INTO hut_tournaments (user_id, tournament_type, tournament_data) VALUES (@u, @t, convert_to(@v, 'UTF8')) ON CONFLICT (user_id, tournament_type) DO NOTHING RETURNING 1";
        await using var tx = await conn.BeginTransactionAsync();
        await using var cmd = new NpgsqlCommand(sql, conn, tx);
        cmd.Parameters.AddWithValue("u", userId);
        cmd.Parameters.AddWithValue("t", Row);
        cmd.Parameters.AddWithValue("v", value);
        if (old != null) cmd.Parameters.AddWithValue("o", old);
        if (await cmd.ExecuteScalarAsync() == null) return (streak, false);
        var coins = Coins[streak - 1];
        // Not paid: the transaction goes back, and the day is not claimed.
        if (!UltimateTeam.Sandbox && !await HutManager.AddPucks(userId, coins, conn, tx))
            throw new InvalidOperationException("daily reward: no hut_general_info row to pay");
        await tx.CommitAsync();
        await HutManager.IncrementVersionInfo(userId, HutManager.VersionType.General);
        Logger.Info($"HUT: {userId} daily reward day {streak}: {coins} coins");
        return (streak, true);
    }
}
