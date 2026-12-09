using System.Collections;
using System.Collections.Concurrent;
using System.Globalization;
using System.Reflection;
using System.Text.RegularExpressions;
using Blaze3SDK.Blaze.GameReporting;
using NLog;
using Npgsql;
using Tdf;
using ZamboniCommonComponents.Structs.TdfTagged;
using GameReport = Blaze3SDK.Blaze.GameReportingLegacy.GameReport;

namespace Zamboni3;

public class Database
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    public readonly static string ConnectionString = Program.ZamboniConfig.DatabaseConnectionString;
    public readonly bool isEnabled;

    private static readonly ConcurrentDictionary<string, HashSet<string>> _knownColumns = new();
    private static readonly Dictionary<string, string> ColumnRenames = new() { ["ctid"] = "ct_id" };

    private ulong fallbackGameIdCounter = 1;

    public Database()
    {
        // A slot (production) with a database configured waits for it: PostgreSQL restarting or
        // still recovering as the slot starts left the slot running all its life without one
        // (reports dropped, clubs off, game ids from 1). Dev and test runs try once, as before.
        var attempts = !string.IsNullOrEmpty(Program.ZamboniConfig.Slot) && !string.IsNullOrEmpty(ConnectionString) ? 30 : 1;
        for (var attempt = 1; ; attempt++)
        {
            try
            {
                using var conn = new NpgsqlConnection(ConnectionString);
                conn.Open();

                isEnabled = true;
                Logger.Warn("Database is accessible.");
                break;
            }
            catch (Exception e)
            {
                if (attempt < attempts)
                {
                    Logger.Warn($"Database not accessible yet ({attempt}/{attempts}): {e.Message}");
                    Thread.Sleep(2000);
                    continue;
                }
                if (attempts > 1)
                {
                    // Exit so systemd restarts the slot and the deploy's health check fails.
                    Logger.Fatal("Database is not accessible; the slot stops");
                    LogManager.Flush();
                    Environment.Exit(1);
                }
                isEnabled = false;
                Logger.Warn("Database is not accessible. Gamedata wont be saved");
                return;
            }
        }

        CreateGameIdSequence();
        CreateGamesTable();
        CreateReportTable();
        CreateSoReportTable();
        CreateOtpReportTable();
        CreateHutReportTable();

        CreateLegacyGamesTable();
        CreateLegacyReportTable();
        CreateLegacyOtpReportTable();
        CreateLegacySoReportTable();
        CreateLegacyHutReportTable();

        CreateUserSettingsTable();
    }

    private void CreateGameIdSequence()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createSequenceQuery = @"
            CREATE SEQUENCE IF NOT EXISTS zamboni_game_id_seq
            START 1
            INCREMENT 1;
        ";

        using var cmd = new NpgsqlCommand(createSequenceQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateGamesTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS games (
                    game_id NUMERIC(20,0) PRIMARY KEY,
                    gtyp VARCHAR,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS reports_vs (
                    game_id NUMERIC(20,0) NOT NULL,
                    user_id NUMERIC(20,0) NOT NULL,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                    PRIMARY KEY (game_id, user_id)
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateSoReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS reports_so (
                    game_id NUMERIC(20,0) NOT NULL,
                    user_id NUMERIC(20,0) NOT NULL,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                    PRIMARY KEY (game_id, user_id)
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateOtpReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS reports_otp (
                    game_id NUMERIC(20,0) NOT NULL,
                    user_id NUMERIC(20,0) NOT NULL,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                    PRIMARY KEY (game_id, user_id)
                );
                -- The EASHL stats read one player's rows (EashlStats).
                CREATE INDEX IF NOT EXISTS reports_otp_user ON reports_otp (user_id);";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateHutReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS reports_hut (
                    game_id NUMERIC(20,0) NOT NULL,
                    user_id NUMERIC(20,0) NOT NULL,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                    PRIMARY KEY (game_id, user_id)
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateLegacyGamesTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS games_l (
                    game_id BIGINT PRIMARY KEY,
                    fnsh BOOLEAN,
                    gtyp INTEGER,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateLegacyReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
            CREATE TABLE IF NOT EXISTS reports_l (
                -- Primary Keys / Identifiers
                game_id BIGINT NOT NULL,
                user_id BIGINT NOT NULL,
                created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                PRIMARY KEY (game_id, user_id)
            );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateLegacySoReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
            CREATE TABLE IF NOT EXISTS so_reports_l (
                -- Primary Keys / Identifiers (Assumed)
                game_id BIGINT NOT NULL,
                user_id BIGINT NOT NULL,
                created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                PRIMARY KEY (game_id, user_id)
            );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateLegacyOtpReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
                CREATE TABLE IF NOT EXISTS otp_reports_l (
                    -- Primary Keys / Identifiers
                    game_id BIGINT NOT NULL,
                    user_id BIGINT NOT NULL,
                    created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                    PRIMARY KEY (game_id, user_id)
                );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateLegacyHutReportTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
            CREATE TABLE IF NOT EXISTS hut_reports_l (
                -- Primary Keys / Identifiers
                game_id BIGINT NOT NULL,
                user_id BIGINT NOT NULL,
                created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
                PRIMARY KEY (game_id, user_id)
            );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    private void CreateUserSettingsTable()
    {
        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();

        const string createTableQuery = @"
            CREATE TABLE IF NOT EXISTS user_settings (
                user_id BIGINT NOT NULL,
                config_key TEXT NOT NULL,
                config_value TEXT NOT NULL,
                PRIMARY KEY (user_id, config_key)
            );";

        using var cmd = new NpgsqlCommand(createTableQuery, conn);
        cmd.ExecuteNonQuery();
    }

    public static async Task<SortedDictionary<string, string>> GetAllUserSettings(long userId)
    {
        var settings = new SortedDictionary<string, string>();

        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        const string sql = "SELECT config_key, config_value FROM user_settings WHERE user_id = @userId;";

        await using var cmd = new NpgsqlCommand(sql, conn);
        cmd.Parameters.AddWithValue("@userId", userId);
        await using var reader = await cmd.ExecuteReaderAsync();

        while (await reader.ReadAsync())
        {
            settings.Add(reader.GetString(0), reader.GetString(1));
        }

        return settings;
    }

    // Every user's value of one setting: (user id, value).
    public static async Task<List<(long UserId, string Value)>> GetUserSettingForAll(string configKey)
    {
        var rows = new List<(long, string)>();
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();
        const string sql = "SELECT user_id, config_value FROM user_settings WHERE config_key = @configKey;";
        await using var cmd = new NpgsqlCommand(sql, conn);
        cmd.Parameters.AddWithValue("@configKey", configKey);
        await using var reader = await cmd.ExecuteReaderAsync();
        while (await reader.ReadAsync()) rows.Add((reader.GetInt64(0), reader.GetString(1)));
        return rows;
    }

    public static async Task<string> GetUserSetting(long userId, string configKey)
    {
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        const string sql = "SELECT config_value FROM user_settings WHERE user_id = @userId AND config_key = @configKey;";

        await using var cmd = new NpgsqlCommand(sql, conn);
        cmd.Parameters.AddWithValue("@userId", userId);
        cmd.Parameters.AddWithValue("@configKey", configKey);
        await using var reader = await cmd.ExecuteReaderAsync();

        if (await reader.ReadAsync())
        {
            return reader.GetString(0);
        }

        return "";
    }

    public static async Task SetUserSetting(long userId, string configKey, string configValue)
    {
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        const string sql = @"
        INSERT INTO user_settings (user_id, config_key, config_value)
        VALUES (@user_id, @config_key, @config_value)
        ON CONFLICT (user_id, config_key) 
        DO UPDATE SET config_value = EXCLUDED.config_value;";

        await using var cmd = new NpgsqlCommand(sql, conn);
        cmd.Parameters.AddWithValue("@user_id", userId);
        cmd.Parameters.AddWithValue("@config_key", configKey);
        cmd.Parameters.AddWithValue("@config_value", configValue);

        await cmd.ExecuteNonQueryAsync();
    }

    public async Task InsertReport(SubmitGameReportRequest request, ulong reporterUserId)
    {
        await InsertGameData(request);
        await InsertReportData(request, reporterUserId);
    }

    private static async Task InsertGameData(SubmitGameReportRequest request)
    {
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        var gameId = (decimal)request.mGameReport.mGameReportingId;
        var gameType = request.mGameReport.mGameTypeName;
        var reportData = ((Report)request.mGameReport.mReport).mGameInfoReport;

        var row = new Dictionary<string, object>();
        await CollectColumns(conn, "games", reportData, row);
        await UpsertRow(conn, "games", gameId, null, row, gameType);
    }

    // A report's fields, and those of the structs and maps in it, as one row's columns: a column
    // named twice keeps its last value, as one upsert per column left it.
    private static async Task CollectColumns(NpgsqlConnection conn, string table, object obj, Dictionary<string, object> row)
    {
        foreach (var field in obj.GetType().GetFields(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance))
        {
            var value = field.GetValue(obj);
            if (value == null) continue;

            if (value is IDictionary dict)
            {
                foreach (DictionaryEntry entry in dict)
                    await AddColumn(conn, table, row, entry.Key.ToString()!, entry.Value);
                continue;
            }

            if (!field.FieldType.IsPrimitive && field.FieldType != typeof(string) && field.FieldType != typeof(decimal))
            {
                await CollectColumns(conn, table, value, row);
                continue;
            }

            var tag = field.GetCustomAttribute<TdfMember>()?.Tag;
            if (tag != null) await AddColumn(conn, table, row, tag, value);
        }
    }

    private static async Task AddColumn(NpgsqlConnection conn, string table, Dictionary<string, object> row, string tag, object? value)
    {
        var mapped = MapType(value);
        if (await Column(conn, table, tag, mapped) is { } column) row[column] = mapped;
    }

    // One statement per row. The games row's gtyp is set by its first report only.
    private static async Task UpsertRow(NpgsqlConnection conn, string table, decimal gameId, ulong? userId,
        Dictionary<string, object> row, string? gameType = null)
    {
        var keys = userId.HasValue ? "game_id, user_id" : "game_id";
        var columns = new List<string> { keys };
        var values = new List<string> { userId.HasValue ? "@game_id, @user_id" : "@game_id" };
        await using var cmd = new NpgsqlCommand { Connection = conn };
        cmd.Parameters.AddWithValue("game_id", gameId);
        if (userId.HasValue) cmd.Parameters.AddWithValue("user_id", (decimal)userId.Value);
        if (gameType != null)
        {
            columns.Add("gtyp");
            values.Add("@gtyp");
            cmd.Parameters.AddWithValue("gtyp", gameType);
        }

        var i = 0;
        foreach (var (column, value) in row)
        {
            columns.Add(column);
            values.Add("@v" + i);
            cmd.Parameters.AddWithValue("v" + i++, value);
        }

        var update = row.Count == 0 ? "NOTHING" : "UPDATE SET " + string.Join(", ", row.Keys.Select(c => $"{c} = EXCLUDED.{c}"));
        cmd.CommandText = $"INSERT INTO {table} ({string.Join(", ", columns)}) VALUES ({string.Join(", ", values)}) " +
                          $"ON CONFLICT ({keys}) DO {update};";
        await cmd.ExecuteNonQueryAsync();
    }

    private static async Task InsertReportData(SubmitGameReportRequest request, ulong reporterUserId)
    {
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        var table = request.mGameReport.mGameTypeName switch
        {
            "gameType1" => "reports_vs",
            "gameType2" => "reports_so",
            "gameType3" => "reports_otp",
            "gameType6" => "reports_hut",
            // EASHL's other games (club and Drop-In) are team games like Online Team Play.
            _ => "reports_otp"
        };

        var gameId = (decimal)request.mGameReport.mGameReportingId;
        // A player dropped in the first seconds of a match reports no player data (live,
        // 2026-10-31: this threw and the game got ERR_SYSTEM back).
        var reportData = request.mGameReport.mReport is Report report ? report.mPlayerReports : null;
        if (reportData is null) return;

        foreach (var user_id in reportData.Keys)
        {
            // A player's line from their own report is kept: other reports only add a row.
            var row = new Dictionary<string, object>();
            var ownLineStored = OwnLines.ContainsKey(((ulong)gameId, user_id));
            if (!ownLineStored) await CollectColumns(conn, table, reportData[user_id], row);
            await UpsertRow(conn, table, gameId, user_id, row);
            if (user_id == reporterUserId) NoteOwnLine((ulong)gameId, user_id);
        }
    }

    private static object MapType(object? val)
    {
        return val switch
        {
            ulong uLongValue => (decimal)uLongValue,
            uint uIntValue => (long)uIntValue,
            ushort uShortValue => (int)uShortValue,
            _ => val ?? DBNull.Value
        };
    }

    private static object ParseLegacy(string raw)
    {
        if (long.TryParse(raw, out var l)) return l;
        if (double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out var d)) return d;
        return raw;
    }

    // The (game, player) lines stored from the player's own report, with when. Per line, not a
    // list cut to its newest 100 entries: one 12-player game filled that and its first reporter's
    // own line was overwritten by a later partial copy. A game's reports come within minutes,
    // and reports of a game the server no longer knows are dropped (GameReportingComponent).
    private static readonly ConcurrentDictionary<(ulong Game, ulong Player), DateTime> OwnLines = new();

    private static void NoteOwnLine(ulong game, ulong player)
    {
        var now = DateTime.UtcNow;
        foreach (var (key, at) in OwnLines)
            if (now - at > TimeSpan.FromDays(1)) OwnLines.TryRemove(key, out _);
        OwnLines[(game, player)] = now;
    }

    public async Task InsertLegacyReport(GameReport report, long reporterUserId)
    {
        await using var conn = new NpgsqlConnection(ConnectionString);
        await conn.OpenAsync();

        const string insertGameQuery = @"
            INSERT INTO games_l (
                game_id, fnsh, gtyp
            ) VALUES (
                @game_id, @fnsh, @gtyp
            )
            ON CONFLICT (game_id) DO NOTHING;";

        await using var cmd = new NpgsqlCommand(insertGameQuery, conn);
        cmd.Parameters.AddWithValue("game_id", (decimal)report.mGameReportingId);
        cmd.Parameters.AddWithValue("fnsh", report.mFinished);
        cmd.Parameters.AddWithValue("gtyp", (long)report.mGameTypeId);
        await cmd.ExecuteNonQueryAsync();

        var gameAttributeMap = report.mAttributeMap;
        foreach (var key in gameAttributeMap.Keys)
        {
            var raw = gameAttributeMap[key];
            if (await Column(conn, "games_l", key, ParseLegacy(raw)) is not { } column) continue;
            var insertGameAttributeQuery = $@"
                INSERT INTO games_l (game_id, {column})
                    VALUES (@game_id, @value)
                ON CONFLICT (game_id) DO UPDATE
                    SET {column} = EXCLUDED.{column};";

            await using var cmd1 = new NpgsqlCommand(insertGameAttributeQuery, conn);
            cmd1.Parameters.AddWithValue("game_id", (decimal)report.mGameReportingId);

            cmd1.Parameters.AddWithValue("value", ParseLegacy(raw));

            await cmd1.ExecuteNonQueryAsync();
        }

        var tableName = "reports_l";
        switch (report.mGameTypeId)
        {
            case 1:
                tableName = "reports_l";
                break;
            case 2:
                tableName = "so_reports_l";
                break;
            case 3:
                tableName = "otp_reports_l";
                break;
            case 6:
                tableName = "hut_reports_l";
                break;
        }

        var mPlayerReportMap = report.mPlayerReportMap;
        foreach (var userId in mPlayerReportMap.Keys)
        {
            var insertPlayerQuery = $@"
                INSERT INTO {tableName} ( 
                    game_id, user_id
                ) VALUES (
                    @game_id, @user_id
                )
                ON CONFLICT (game_id, user_id) DO NOTHING;";

            await using var cmd1 = new NpgsqlCommand(insertPlayerQuery, conn);
            cmd1.Parameters.AddWithValue("game_id", (long)report.mGameReportingId);
            cmd1.Parameters.AddWithValue("user_id", userId);
            await cmd1.ExecuteNonQueryAsync();
        }

        foreach (var pl in mPlayerReportMap.Keys)
        {
            if (OwnLines.ContainsKey(((ulong)report.mGameReportingId, (ulong)pl))) continue;
            foreach (var key in mPlayerReportMap[pl].mAttributeMap.Keys)
            {
                if (await Column(conn, tableName, key, ParseLegacy(mPlayerReportMap[pl].mAttributeMap[key])) is not { } column) continue;
                var insertPlayerAttributeQuery = $@"
                    INSERT INTO {tableName} (game_id, user_id, {column})
                        VALUES (@game_id, @user_id, @value)
                    ON CONFLICT (game_id, user_id) DO UPDATE
                        SET {column} = EXCLUDED.{column};";

                await using var cmd1 = new NpgsqlCommand(insertPlayerAttributeQuery, conn);
                cmd1.Parameters.AddWithValue("game_id", (long)report.mGameReportingId);
                cmd1.Parameters.AddWithValue("user_id", pl);

                cmd1.Parameters.AddWithValue("value", ParseLegacy(mPlayerReportMap[pl].mAttributeMap[key]));
                await cmd1.ExecuteNonQueryAsync();
            }

            if (pl == reporterUserId) NoteOwnLine((ulong)report.mGameReportingId, (ulong)pl);
        }
    }

    // Report field tags and attribute names become column names, and they are the client's own
    // text: only plain lower-case names (the game's tags, e.g. post, swin, gendphase) are kept,
    // quoted wherever they go into SQL. Anything else would be SQL. PostgreSQL allows 1600
    // columns a table; past MaxColumns new names are dropped rather than break the table.
    private static readonly Regex SafeColumn = new(@"^[a-z0-9_]{1,63}\z");
    private const int MaxColumns = 1000;

    // The quoted column for a report key, added to the table if new; null for a key that is skipped.
    private static async Task<string?> Column(NpgsqlConnection conn, string table, string key, object? sampleValue)
    {
        var column = key.ToLowerInvariant();
        if (ColumnRenames.TryGetValue(column, out var renamed)) column = renamed;
        if (!SafeColumn.IsMatch(column))
        {
            Logger.Warn($"{table}: report key skipped, not a plain name ({column.Length} chars)");
            return null;
        }
        var columns = await Columns(conn, table);
        if (!columns.Contains(column))
        {
            if (columns.Count >= MaxColumns)
            {
                Logger.Warn($"{table}: report key {column} skipped, the table has {columns.Count} columns");
                return null;
            }
            await using var cmd = new NpgsqlCommand($"ALTER TABLE {table} ADD COLUMN IF NOT EXISTS \"{column}\" {InferType(sampleValue)}", conn);
            await cmd.ExecuteNonQueryAsync();
            _knownColumns.AddOrUpdate(table, _ => new HashSet<string> { column }, (_, cols) => new HashSet<string>(cols) { column });
        }
        return $"\"{column}\"";
    }

    private static string InferType(object? val) => val switch
    {
        ulong or decimal => "NUMERIC(20,0)",
        uint or long or int or ushort or short => "BIGINT",
        double or float => "DOUBLE PRECISION",
        bool => "BOOLEAN",
        _ => "TEXT",
    };

    // A table's columns, read once; only Column adds any. A set handed out never changes (an
    // added column replaces it), so the EASHL stats can read one while a report is written.
    public static async Task<IReadOnlySet<string>> Columns(NpgsqlConnection conn, string table)
    {
        if (_knownColumns.TryGetValue(table, out var cols)) return cols;
        return _knownColumns.GetOrAdd(table, await LoadColumns(conn, table));
    }

    private static async Task<HashSet<string>> LoadColumns(NpgsqlConnection conn, string table)
    {
        var cols = new HashSet<string>();
        await using var cmd = new NpgsqlCommand("SELECT column_name FROM information_schema.columns " + "WHERE table_schema = 'public' AND table_name = @t", conn);
        cmd.Parameters.AddWithValue("t", table);
        await using var reader = await cmd.ExecuteReaderAsync();
        while (await reader.ReadAsync()) cols.Add(reader.GetString(0));
        return cols;
    }

    public ulong GetNextGameId()
    {
        if (!isEnabled) return fallbackGameIdCounter++;

        using var conn = new NpgsqlConnection(ConnectionString);
        conn.Open();
        //TODO: PSQL overflows at 9 quintillion. Though game client cant receive a game id max of 18 quintillion.
        using var cmd = new NpgsqlCommand("SELECT nextval('zamboni_game_id_seq');", conn);
        var result = cmd.ExecuteScalar();

        if (result == null || result == DBNull.Value)
            throw new InvalidOperationException("Sequence returned no value.");

        return (ulong)(long)result;
    }
}