using System.Text;
using Blaze3SDK;
using BlazeCommon;
using NLog;
using Npgsql;
using ZamboniUltimateTeam;

namespace Zamboni3;

// Hockey Ultimate Team (tools/zamboni/ZamboniUltimateTeam): the CardHouse component,
// on when DatabaseConnectionString names a PostgreSQL database. Its static card
// tables (fcc_*) come from the pg_dump files in its Static folder, loaded on first
// start; its packs, tournaments and settings from the yml files beside the server.
public class UltimateTeamHost : IServerProvider
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // A connection with no signed-in player (never logged in, or its session was taken over by
    // a second login) is refused: HUT has no user 0, and every handler acts on this id.
    public long GetUserIdByConnectionId(long connectionId) =>
        ServerManager.GetServerPlayerByConnectionId(connectionId)?.UserIdentification.mBlazeId
        ?? throw new BlazeRpcException(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);

    public string GetUserNameByUserId(long userId) =>
        ServerManager.GetServerPlayers().Values.FirstOrDefault(p => p.UserIdentification.mBlazeId == userId)
            ?.UserIdentification.mName ?? "";

    public static bool Start(string connectionString)
    {
        try
        {
            var hutDir = Path.Combine(AppContext.BaseDirectory, "hut");
            foreach (var yml in Directory.GetFiles(hutDir, "*.yml"))
                if (!File.Exists(Path.GetFileName(yml))) File.Copy(yml, Path.GetFileName(yml));
            var staticDir = Path.Combine(hutDir, "Static");
            LoadStaticTables(connectionString, staticDir);
            FillConsumableAttributes(connectionString);
            RenumberLogoCards(connectionString);
            UltimateTeam.JerseyNumbers = LoadJerseyNumbers(connectionString);
            UltimateTeam.KitUniforms = LoadKitUniforms(connectionString);
            UltimateTeam.BadgeTeams = LoadBadgeTeams(connectionString);
            UltimateTeam.Initialize(connectionString, new UltimateTeamHost());
            var config = Program.ZamboniConfig;
            UltimateTeam.MinimumCredits = Math.Max(0, config.HutMinimumCredits);
            UltimateTeam.StartingCredits = Math.Max(0, config.HutStartingCredits);
            UltimateTeam.GameCredits = (config.HutWinCredits, config.HutDrawCredits, config.HutLossCredits);
            UltimateTeam.SandboxCredits = Math.Max(0, config.HutSandboxCredits);
            // HUT Online Seasons: a matchmade HUT game the club plays in is a season game (none in
            // the sandbox: nothing in HUT is ranked). Players are keyed by account id, which is
            // the Blaze id.
            UltimateTeam.IsSeasonGame = (userId, gameId) => !UltimateTeam.Sandbox &&
                ServerManager.GetServerGame((ulong)gameId) is { Matchmade: true } game && ResultForwarder.IsUltimateTeam(game) &&
                game.ServerPlayers.ContainsKey(userId);
            UltimateTeam.SeasonGameFinished = (userId, result) =>
                Components.Blaze.SportsSeasonsComponent.RecordResult(userId, (int)result);
            Logger.Info("Hockey Ultimate Team on");
            return true;
        }
        catch (Exception e)
        {
            Logger.Error($"Hockey Ultimate Team off: {e.Message}");
            return false;
        }
    }

    // Contracts, training and healing cards made before they carried their amount (as
    // HutCardFactory gives it: every attribute slot) showed "+0": they get it now.
    private static void FillConsumableAttributes(string connectionString)
    {
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using var cmd = new NpgsqlCommand(
            "DO $$ BEGIN IF to_regclass('public.hut_cards') IS NOT NULL THEN " +
            "UPDATE hut_cards h SET attributes = array_fill(LEAST(c.value, 255), ARRAY[8])::smallint[] " +
            "  FROM fcc_contractcards c WHERE c.carddbid = h.db_id AND h.sub_type IN (86, 201) AND cardinality(h.attributes) = 0; " +
            "UPDATE hut_cards h SET attributes = array_fill(LEAST(t.amount, 255), ARRAY[8])::smallint[] " +
            "  FROM fcc_trainingcards t WHERE t.carddbid = h.db_id AND h.sub_type BETWEEN 51 AND 78 AND cardinality(h.attributes) = 0; " +
            "UPDATE hut_cards h SET attributes = array_fill(LEAST(x.amount, 255), ARRAY[8])::smallint[] " +
            "  FROM fcc_healingcards x WHERE x.carddbid = h.db_id AND h.sub_type IN (95, 96, 97, 98, 211, 212, 213, 214) AND cardinality(h.attributes) = 0; " +
            "END IF; END $$", conn);
        cmd.ExecuteNonQuery();
    }

    // Each player card's jersey number (fcc_playercards.jerseynum, tools/hut_cards.py); a card
    // set made before it had the column gives none (the game shows 0).
    private static Dictionary<uint, byte> LoadJerseyNumbers(string connectionString)
    {
        var numbers = new Dictionary<uint, byte>();
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using (var has = new NpgsqlCommand("SELECT 1 FROM information_schema.columns " +
                                           "WHERE table_name = 'fcc_playercards' AND column_name = 'jerseynum'", conn))
            if (has.ExecuteScalar() == null) return numbers;
        using var cmd = new NpgsqlCommand("SELECT carddbid, jerseynum FROM fcc_playercards WHERE jerseynum > 0", conn);
        using var reader = cmd.ExecuteReader();
        while (reader.Read()) numbers[(uint)reader.GetInt32(0)] = (byte)Math.Min(reader.GetInt32(1), 99);
        Logger.Info($"HUT: jersey numbers for {numbers.Count} player cards");
        return numbers;
    }

    // A logo card was 6000000 + its team; it is 6000000 + its team's art id now (fcc_badges,
    // tools/hut_cards.py), as My Collection draws its picture from it. Owned logo cards of the old
    // numbering get the new one (an NHL team's is unchanged), before the sandbox grant would
    // give the club the new card a second time.
    private static void RenumberLogoCards(string connectionString)
    {
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using var cmd = new NpgsqlCommand(
            "DO $$ BEGIN IF to_regclass('public.hut_cards') IS NOT NULL THEN " +
            "UPDATE hut_cards h SET db_id = b.carddbid FROM fcc_badges b " +
            "  WHERE h.sub_type = 13 AND h.team_id = b.teamid AND h.db_id = 6000000 + h.team_id AND h.db_id <> b.carddbid; " +
            "END IF; END $$", conn);
        cmd.ExecuteNonQuery();
    }

    private static Dictionary<uint, uint> LoadBadgeTeams(string connectionString)
    {
        var teams = new Dictionary<uint, uint>();
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using var cmd = new NpgsqlCommand("SELECT carddbid, teamid FROM fcc_badges", conn);
        using var reader = cmd.ExecuteReader();
        while (reader.Read()) teams[(uint)reader.GetInt64(0)] = (uint)reader.GetInt32(1);
        return teams;
    }

    // Each team's home and away jersey numbers (fcc_kituniforms, tools/hut_cards.py).
    private static Dictionary<uint, (uint, uint)> LoadKitUniforms(string connectionString)
    {
        var uniforms = new Dictionary<uint, (uint, uint)>();
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using (var has = new NpgsqlCommand("SELECT to_regclass('public.fcc_kituniforms')::text", conn))
            if (has.ExecuteScalar() is null or DBNull) return uniforms;
        using var cmd = new NpgsqlCommand("SELECT teamid, home, away FROM fcc_kituniforms", conn);
        using var reader = cmd.ExecuteReader();
        while (reader.Read()) uniforms[(uint)reader.GetInt32(0)] = ((uint)reader.GetInt32(1), (uint)reader.GetInt32(2));
        Logger.Info($"HUT: uniforms for {uniforms.Count} teams' jerseys");
        return uniforms;
    }

    // Each dump: its CREATE TABLE, then the rows between "COPY ... FROM stdin;" and "\.".
    // A table is (re)loaded when its file changed since it was loaded (hut_static_files
    // keeps each file's hash): a new card set (tools/hut_cards.py) replaces the old one.
    private static void LoadStaticTables(string connectionString, string dir)
    {
        using var conn = new NpgsqlConnection(connectionString);
        conn.Open();
        using (var cmd = new NpgsqlCommand(
                   "CREATE TABLE IF NOT EXISTS hut_static_files (file VARCHAR PRIMARY KEY, sha VARCHAR)", conn))
            cmd.ExecuteNonQuery();
        foreach (var file in Directory.GetFiles(dir, "*.sql").OrderBy(f => f))
        {
            var name = Path.GetFileName(file);
            var sha = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(file)));
            using (var known = new NpgsqlCommand("SELECT sha FROM hut_static_files WHERE file = @f", conn))
            {
                known.Parameters.AddWithValue("f", name);
                if (known.ExecuteScalar() as string == sha) continue;
            }
            // The dumps of the NHL card set name some tables fcc12_*; the code reads fcc_*.
            var lines = File.ReadAllLines(file, Encoding.UTF8).Select(l => l.Replace("public.fcc12_", "public.fcc_")).ToArray();
            var create = new StringBuilder();
            string? table = null;
            for (var i = 0; i < lines.Length; ++i)
            {
                var line = lines[i];
                if (line.StartsWith("CREATE TABLE "))
                {
                    table = line["CREATE TABLE ".Length..].Split(' ')[0];
                    for (; i < lines.Length; ++i)
                    {
                        create.AppendLine(lines[i]);
                        if (lines[i].TrimEnd().EndsWith(");")) break;
                    }
                    continue;
                }
                if (!line.StartsWith("COPY ") || table == null) continue;

                // One transaction: the other slot (blue/green) may be serving HUT from this
                // table; it sees the old one until the new one is complete.
                using var tx = conn.BeginTransaction();
                using (var drop = new NpgsqlCommand($"DROP TABLE IF EXISTS {table}", conn)) drop.ExecuteNonQuery();
                using (var cmd = new NpgsqlCommand(create.ToString(), conn)) cmd.ExecuteNonQuery();
                var rows = 0;
                using (var writer = conn.BeginTextImport(line.TrimEnd(';').Replace(" FROM stdin", " FROM STDIN")))
                {
                    for (++i; i < lines.Length && lines[i] != "\\."; ++i, ++rows) writer.WriteLine(lines[i]);
                }
                using (var done = new NpgsqlCommand(
                           "INSERT INTO hut_static_files (file, sha) VALUES (@f, @s) ON CONFLICT (file) DO UPDATE SET sha = @s", conn))
                {
                    done.Parameters.AddWithValue("f", name);
                    done.Parameters.AddWithValue("s", sha);
                    done.ExecuteNonQuery();
                }
                Logger.Info($"HUT: loaded {table} ({rows} rows) from {name}");
                // A club's player card (sub types 0-5: the positions) whose player the new set
                // lacks would stop HUT loading for that club. The others take their player's
                // team in the new set.
                if (table == "public.fcc_playercards")
                {
                    // Rather than leave a hole in its lines, it becomes another player of its
                    // position, the closest in rating the club lacks.
                    using var orphans = new NpgsqlCommand(
                        "DO $$ BEGIN IF to_regclass('public.hut_cards') IS NOT NULL THEN " +
                        "WITH o AS (SELECT card_id, user_id, sub_type, rating FROM hut_cards " +
                        "  WHERE sub_type <= 5 AND db_id NOT IN (SELECT carddbid FROM fcc_playercards)), " +
                        "p AS (SELECT o.card_id, (SELECT f.carddbid FROM fcc_playercards f " +
                        "  WHERE f.fieldpos = o.sub_type AND f.legacy = 0 " +
                        "  AND f.carddbid NOT IN (SELECT db_id FROM hut_cards x WHERE x.user_id = o.user_id) " +
                        "  ORDER BY abs(f.rating - o.rating), random() LIMIT 1) AS db_id FROM o) " +
                        "UPDATE hut_cards h SET db_id = f.carddbid, rating = f.rating, rare_flag = f.rare, " +
                        "  preferred_position_id = f.preferredposition, attributes = ARRAY[f.attribute1, f.attribute2, " +
                        "  f.attribute3, f.attribute4, f.attribute5, f.attribute6, f.attribute7, f.attribute8]::smallint[] " +
                        "FROM p JOIN fcc_playercards f ON f.carddbid = p.db_id WHERE h.card_id = p.card_id; " +
                        "DELETE FROM hut_cards WHERE sub_type <= 5 AND db_id NOT IN (SELECT carddbid FROM fcc_playercards); " +
                        "UPDATE hut_cards h SET team_id = f.teamid FROM fcc_playercards f " +
                        "WHERE h.sub_type <= 5 AND h.db_id = f.carddbid; " +
                        "END IF; END $$", conn);
                    orphans.ExecuteNonQuery();
                }
                tx.Commit();
                break;
            }
        }
    }
}
