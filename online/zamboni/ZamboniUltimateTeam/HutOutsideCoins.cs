using Npgsql;
using NLog;

namespace ZamboniUltimateTeam;

// Coins earned outside HUT: the game's other modes pay coins after a full game, kept in the player's own
// save up to 2,500, and Extras > Redeem Coin Reward hands that balance in (setSpecialReward 410,
// PLAY_OUTSIDE_HUT, PARM). Most of those games are offline, so the amount is the game's word. There is no
// limit on how often a player claims; one claim pays at most MaxBalance, more than which no game holds.
// The Rust server's hut/outside.rs is the same.
public static class HutOutsideCoins
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // The most the game lets the balance grow to.
    public const int MaxBalance = 2500;

    // Pays a balance earned outside HUT: the coins paid (0 without a club).
    public static async Task<int> Pay(long userId, int asked)
    {
        var coins = Math.Min(asked, MaxBalance);
        if (coins <= 0) return 0;
        await using var conn = new NpgsqlConnection(UltimateDatabase.ConnectionString);
        await conn.OpenAsync();
        await using var tx = await conn.BeginTransactionAsync();
        if (!UltimateTeam.Sandbox && !await HutManager.AddPucks(userId, coins, conn, tx)) return 0;
        await tx.CommitAsync();
        await HutManager.IncrementVersionInfo(userId, HutManager.VersionType.General);
        Logger.Info($"HUT: {userId} earned {asked} outside HUT: {coins} coins paid");
        return coins;
    }
}
