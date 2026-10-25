using System.Text;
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

    public long GetUserIdByConnectionId(long connectionId) =>
        ServerManager.GetServerPlayerByConnectionId(connectionId)?.UserIdentification.mBlazeId ?? 0;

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
            UltimateTeam.Initialize(connectionString, new UltimateTeamHost());
            var config = Program.ZamboniConfig;
            UltimateTeam.MinimumCredits = Math.Max(0, config.HutMinimumCredits);
            UltimateTeam.StartingCredits = Math.Max(0, config.HutStartingCredits);
            UltimateTeam.GameCredits = (config.HutWinCredits, config.HutDrawCredits, config.HutLossCredits);
            Logger.Info("Hockey Ultimate Team on");
            return true;
        }
        catch (Exception e)
        {
            Logger.Error($"Hockey Ultimate Team off: {e.Message}");
            return false;
        }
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
                // lacks would stop HUT loading for that club: it goes. The others take their
                // player's team in the new set.
                if (table == "public.fcc_playercards")
                {
                    using var orphans = new NpgsqlCommand(
                        "DO $$ BEGIN IF to_regclass('public.hut_cards') IS NOT NULL THEN " +
                        "DELETE FROM hut_cards WHERE sub_type <= 5 AND db_id NOT IN (SELECT carddbid FROM fcc_playercards); " +
                        "UPDATE hut_cards h SET team_id = f.teamid FROM fcc_playercards f " +
                        "WHERE h.sub_type <= 5 AND h.db_id = f.carddbid; " +
                        "END IF; END $$", conn);
                    orphans.ExecuteNonQuery();
                }
                break;
            }
        }
    }
}
