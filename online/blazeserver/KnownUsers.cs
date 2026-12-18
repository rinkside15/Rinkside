using System.Collections.Concurrent;
using Blaze3SDK.Blaze;
using NLog;
using Npgsql;

namespace Zamboni3;

// Every player who has signed in, by blaze id (= XUID): the game looks players up by id when
// they are not online (GM Connected's league members, online/matchserver/gmconnected.py), and an
// id the server cannot name fails the whole lookup ("server not available" on Select Team or the
// league hub). Kept in memory and in Postgres table known_users, so a server restart or a slot
// switch does not forget the league members who have not signed in since; anyone else is asked
// of the match server (every player is one of its accounts).
public static class KnownUsers
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    private static readonly ConcurrentDictionary<long, UserIdentification> Cache = new();
    // Ids nobody could name, for MissTtl: a repeated lookup of unknown ids used to cost a database
    // query and a match server request every time. Cleared whole past MaxMisses.
    private static readonly ConcurrentDictionary<long, DateTime> Misses = new();
    private static readonly TimeSpan MissTtl = TimeSpan.FromMinutes(1);
    private const int MaxMisses = 100_000;

    private static bool Enabled => Program.Database?.isEnabled == true;

    public static void CreateTable()
    {
        if (!Enabled) return;
        try
        {
            using var conn = Open();
            using var cmd = new NpgsqlCommand(@"
                CREATE TABLE IF NOT EXISTS known_users (
                    blaze_id BIGINT PRIMARY KEY,
                    xuid BIGINT NOT NULL,
                    name TEXT NOT NULL,
                    seen BIGINT NOT NULL
                );", conn);
            cmd.ExecuteNonQuery();
        }
        catch (Exception e)
        {
            Logger.Warn($"known_users: couldn't create the table: {e.Message}");
        }
    }

    public static void Remember(UserIdentification user)
    {
        Cache[user.mBlazeId] = user;
        if (!Enabled) return;
        // Off the sign-in: a slow or lost database must not hold the login up.
        _ = Task.Run(() => Store(user));
    }

    private static void Store(UserIdentification user)
    {
        try
        {
            using var conn = Open();
            using var cmd = new NpgsqlCommand(
                "INSERT INTO known_users (blaze_id, xuid, name, seen) VALUES (@b, @x, @n, @s) " +
                "ON CONFLICT (blaze_id) DO UPDATE SET xuid = @x, name = @n, seen = @s", conn);
            cmd.Parameters.AddWithValue("b", user.mBlazeId);
            cmd.Parameters.AddWithValue("x", (long)user.mExternalId);
            cmd.Parameters.AddWithValue("n", user.mName ?? "");
            cmd.Parameters.AddWithValue("s", (long)Util.TimeNow());
            cmd.ExecuteNonQuery();
        }
        catch (Exception e)
        {
            Logger.Warn($"known_users: couldn't remember {user.mName}: {e.Message}");
        }
    }

    // Who an id is: this server's sign-ins, then known_users, then the match server's accounts
    // (a league member who has not signed in since known_users began is still an account).
    public static async Task<UserIdentification?> FindAsync(long id)
    {
        if (id == 0) return null;
        if (Cache.TryGetValue(id, out var user)) return user;
        if (Misses.TryGetValue(id, out var missed) && DateTime.UtcNow - missed < MissTtl) return null;
        if (Enabled && Stored(id) is { } stored) return stored;  // not cached: a sign-in on the other slot may rename them
        var name = await ResultForwarder.AccountName((ulong)id);
        if (string.IsNullOrEmpty(name))
        {
            if (Misses.Count >= MaxMisses) Misses.Clear();
            Misses[id] = DateTime.UtcNow;
            Logger.Info($"known_users: no account for {id:X16}");
            return null;
        }
        user = Identity(id, (ulong)id, name);
        Remember(user);
        Logger.Info($"known_users: {id:X16} is {name} (match server)");
        return user;
    }

    private static UserIdentification? Stored(long id)
    {
        try
        {
            using var conn = Open();
            using var cmd = new NpgsqlCommand("SELECT xuid, name FROM known_users WHERE blaze_id = @b", conn);
            cmd.Parameters.AddWithValue("b", id);
            using var reader = cmd.ExecuteReader();
            return reader.Read() ? Identity(id, (ulong)reader.GetInt64(0), reader.GetString(1)) : null;
        }
        catch (Exception e)
        {
            Logger.Warn($"known_users: couldn't look up {id:X16}: {e.Message}");
            return null;
        }
    }

    // A player's blaze id by name (any case): signed in now, then known_users; 0 for no one.
    public static long IdByName(string name)
    {
        if (ServerManager.GetServerPlayerByName(name) is { } online) return online.UserIdentification.mBlazeId;
        foreach (var u in Cache.Values)
            if (string.Equals(u.mName, name, StringComparison.OrdinalIgnoreCase)) return u.mBlazeId;
        if (!Enabled) return 0;
        try
        {
            using var conn = Open();
            using var cmd = new NpgsqlCommand(
                "SELECT blaze_id FROM known_users WHERE lower(name) = lower(@n) ORDER BY seen DESC LIMIT 1", conn);
            cmd.Parameters.AddWithValue("n", name);
            return cmd.ExecuteScalar() is long id ? id : 0;
        }
        catch (Exception e)
        {
            Logger.Warn($"known_users: couldn't look up {name}: {e.Message}");
            return 0;
        }
    }

    // As AuthenticationComponent makes a sign-in's.
    private static UserIdentification Identity(long id, ulong xuid, string name) => new()
    {
        mAccountId = id,
        mAccountLocale = 1701729619,
        mBlazeId = id,
        mExternalId = xuid,
        mName = name,
        mORIG = xuid
    };

    private static NpgsqlConnection Open()
    {
        var conn = new NpgsqlConnection(Database.ConnectionString);
        conn.Open();
        return conn;
    }
}
