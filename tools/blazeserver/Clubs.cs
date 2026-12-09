using System.Text.Json;
using Blaze3SDK.Blaze.Clubs;
using NLog;
using Npgsql;

namespace Zamboni3;

// EA SPORTS Hockey League's clubs, kept in PostgreSQL: clubs (a club's settings as the game
// sends them, as JSON), club_members (one club per player) and club_messages (invitations
// a club sends a player, petitions a player sends a club).
public static class Clubs
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // The one clubs domain: NHL clubs, up to 50 players, one club each.
    public const uint Domain = 1;
    public const int MaxMembers = 50;
    public const int MaxGms = 10;

    private static readonly JsonSerializerOptions Json = new() { IncludeFields = true };

    public static bool Enabled => Program.Database.isEnabled;

    public record Member(long UserId, string Name, uint ClubId, MembershipStatus Status, uint Since, string Metadata);

    public record Message(uint Id, MessageType Type, uint ClubId, string ClubName, long SenderId, string SenderName,
                          long ReceiverId, string ReceiverName, uint Time);

    public static void CreateTables()
    {
        if (!Enabled) return;
        using var conn = Open();
        Exec(conn, @"
            CREATE TABLE IF NOT EXISTS clubs (
                club_id BIGSERIAL PRIMARY KEY,
                name TEXT NOT NULL,
                domain_id BIGINT NOT NULL DEFAULT 1,
                settings TEXT NOT NULL,
                tags TEXT NOT NULL DEFAULT '',
                created BIGINT NOT NULL,
                wins INT NOT NULL DEFAULT 0,
                losses INT NOT NULL DEFAULT 0,
                otl INT NOT NULL DEFAULT 0,
                last_game_time BIGINT NOT NULL DEFAULT 0,
                last_result TEXT NOT NULL DEFAULT '',
                last_oppo BIGINT NOT NULL DEFAULT 0,
                last_oppo_name TEXT NOT NULL DEFAULT ''
            );
            CREATE UNIQUE INDEX IF NOT EXISTS clubs_name ON clubs (lower(name));
            CREATE TABLE IF NOT EXISTS club_members (
                user_id BIGINT PRIMARY KEY,
                name TEXT NOT NULL,
                club_id BIGINT NOT NULL,
                status INT NOT NULL,
                since BIGINT NOT NULL,
                metadata TEXT NOT NULL DEFAULT '{}'
            );
            -- Each club listed counts its members (ClubColumns).
            CREATE INDEX IF NOT EXISTS club_members_club ON club_members (club_id);
            CREATE TABLE IF NOT EXISTS club_messages (
                message_id BIGSERIAL PRIMARY KEY,
                type INT NOT NULL,
                club_id BIGINT NOT NULL,
                sender_id BIGINT NOT NULL,
                sender_name TEXT NOT NULL,
                receiver_id BIGINT NOT NULL,
                receiver_name TEXT NOT NULL,
                time BIGINT NOT NULL
            );
            CREATE TABLE IF NOT EXISTS eashl_games (
                game_id NUMERIC(20,0) PRIMARY KEY,
                created BIGINT NOT NULL
            );");
    }

    // An EASHL game (a Drop-In or a club game): its OTP reports count in the EASHL stats;
    // Online Team Play's, in the same reports table, do not.
    public static void NoteEashlGame(ulong gameId)
    {
        if (!Enabled) return;
        using var conn = Open();
        Exec(conn, "INSERT INTO eashl_games (game_id, created) VALUES (@g, @c) ON CONFLICT DO NOTHING",
            ("g", (decimal)gameId), ("c", (long)Util.TimeNow()));
    }

    private static NpgsqlConnection Open()
    {
        var conn = new NpgsqlConnection(Database.ConnectionString);
        conn.Open();
        return conn;
    }

    private static void Exec(NpgsqlConnection conn, string sql, params (string, object)[] args)
    {
        using var cmd = Command(conn, sql, args);
        cmd.ExecuteNonQuery();
    }

    private static NpgsqlCommand Command(NpgsqlConnection conn, string sql, params (string, object)[] args)
    {
        var cmd = new NpgsqlCommand(sql, conn);
        foreach (var (name, value) in args) cmd.Parameters.AddWithValue(name, value);
        return cmd;
    }

    private static List<T> Query<T>(string sql, Func<NpgsqlDataReader, T> read, params (string, object)[] args)
    {
        using var conn = Open();
        using var cmd = Command(conn, sql, args);
        using var reader = cmd.ExecuteReader();
        var list = new List<T>();
        while (reader.Read()) list.Add(read(reader));
        return list;
    }

    // --- clubs ---

    public static string SettingsJson(ClubSettings settings) => JsonSerializer.Serialize(settings, Json);

    public static uint Create(string name, ClubSettings settings, List<string>? tags, long ownerId, string ownerName)
    {
        using var conn = Open();
        using var tx = conn.BeginTransaction();
        uint clubId;
        using (var cmd = Command(conn,
                   "INSERT INTO clubs (name, domain_id, settings, tags, created) VALUES (@n, @d, @s, @t, @c) RETURNING club_id",
                   ("n", name), ("d", (long)Domain), ("s", SettingsJson(settings)), ("t", string.Join("\n", tags ?? new List<string>())),
                   ("c", (long)Util.TimeNow())))
            clubId = (uint)(long)cmd.ExecuteScalar()!;
        AddMember(conn, clubId, ownerId, ownerName, MembershipStatus.CLUBS_OWNER);
        tx.Commit();
        Logger.Info($"Clubs: {ownerName} made club {clubId} \"{name}\"");
        return clubId;
    }

    public static bool NameTaken(string name, uint exceptClub = 0) =>
        Query("SELECT 1 FROM clubs WHERE lower(name) = lower(@n) AND club_id <> @c", _ => 1,
            ("n", name), ("c", (long)exceptClub)).Count > 0;

    private const string ClubColumns =
        "c.club_id, c.name, c.settings, c.tags, c.created, c.last_game_time, c.last_result, c.last_oppo, c.last_oppo_name, " +
        "(SELECT count(*) FROM club_members m WHERE m.club_id = c.club_id) AS members, " +
        "(SELECT count(*) FROM club_members m WHERE m.club_id = c.club_id AND m.status > 0) AS gms";

    private static Club ReadClub(NpgsqlDataReader r)
    {
        var settings = JsonSerializer.Deserialize<ClubSettings>(r.GetString(2), Json);
        var clubId = (uint)r.GetInt64(0);
        var online = (ushort)OnlineMembers(clubId);
        var members = (uint)r.GetInt64(9);
        return new Club
        {
            mClubDomainId = Domain,
            mClubId = clubId,
            mName = r.GetString(1),
            mClubSettings = settings,
            mTagList = r.GetString(3).Split('\n', StringSplitOptions.RemoveEmptyEntries).ToList(),
            mClubInfo = new ClubInfo
            {
                mCreationTime = (uint)r.GetInt64(4),
                mLastGameTime = (uint)r.GetInt64(5),
                mLastActiveTime = Math.Max((uint)r.GetInt64(5), (uint)r.GetInt64(4)),
                mLastGameResult = r.GetString(6),
                mLastOppo = (uint)r.GetInt64(7),
                mLastOppoName = r.GetString(8),
                mMemberCount = members,
                mGmCount = (uint)r.GetInt64(10),
                mAwardCount = 0, mRivalCount = 0,
                mMemberOnlineStatusCounts = new SortedDictionary<MemberOnlineStatus, ushort>
                {
                    [MemberOnlineStatus.CLUBS_MEMBER_OFFLINE] = (ushort)(members - online),
                    [MemberOnlineStatus.CLUBS_MEMBER_ONLINE_INTERACTIVE] = online
                }
            }
        };
    }

    // Club is a struct: FirstOrDefault() of no rows would be a default Club, not null.
    public static Club? Get(uint clubId) =>
        Query($"SELECT {ClubColumns} FROM clubs c WHERE c.club_id = @c", ReadClub, ("c", (long)clubId))
            .Select(c => (Club?)c).FirstOrDefault();

    public static List<Club> Get(IEnumerable<uint> clubIds) =>
        Query($"SELECT {ClubColumns} FROM clubs c WHERE c.club_id = ANY(@c) ORDER BY c.name", ReadClub,
            ("c", clubIds.Select(i => (long)i).ToArray()));

    // Find Club: by name (a part of it), language, region, team, member counts, password.
    public static (List<Club> Clubs, uint Total) Find(FindClubsRequest f)
    {
        var where = new List<string> { "TRUE" };
        var args = new List<(string, object)>();
        if (!string.IsNullOrWhiteSpace(f.mName))
        {
            where.Add("c.name ILIKE @name");
            args.Add(("name", "%" + f.mName.Trim().Replace("%", "").Replace("_", "\\_") + "%"));
        }
        if (f.mClubFilterList is { Count: > 0 })
        {
            where.Add("c.club_id = ANY(@ids)");
            args.Add(("ids", f.mClubFilterList.Select(i => (long)i).ToArray()));
        }
        if (f.mMemberFilterList is { Count: > 0 })
        {
            where.Add("c.club_id IN (SELECT club_id FROM club_members WHERE user_id = ANY(@users))");
            args.Add(("users", f.mMemberFilterList.ToArray()));
        }
        var clubs = Query($"SELECT {ClubColumns} FROM clubs c WHERE {string.Join(" AND ", where)} ORDER BY " +
                          (f.mClubsOrder == ClubsOrder.CLUBS_ORDER_BY_CREATIONTIME ? "c.created DESC" :
                              f.mClubsOrder == ClubsOrder.CLUBS_ORDER_BY_MEMBERCOUNT ? "members DESC" : "c.name"),
            ReadClub, args.ToArray());
        clubs = clubs.Where(c =>
        {
            var s = c.mClubSettings;
            if (!f.mAnyTeamId && f.mTeamId != 0 && s.mTeamId != f.mTeamId) return false;
            if (f.mRegion != 0 && s.mRegion != 0 && s.mRegion != f.mRegion) return false;
            if (!string.IsNullOrEmpty(f.mLanguage) && !string.IsNullOrEmpty(s.mLanguage) && s.mLanguage != f.mLanguage) return false;
            if (f.mMinMemberCount > 0 && c.mClubInfo.mMemberCount < f.mMinMemberCount) return false;
            if (f.mMaxMemberCount > 0 && c.mClubInfo.mMemberCount > f.mMaxMemberCount) return false;
            if (f.mPasswordOption == PasswordOption.CLUB_PASSWORD_NOT_PROTECTED && s.mHasPassword) return false;
            if (f.mPasswordOption == PasswordOption.CLUB_PASSWORD_PROTECTED && !s.mHasPassword) return false;
            if (f.mTagList is { Count: > 0 })
            {
                var tags = c.mTagList.Select(t => t.ToLowerInvariant()).ToHashSet();
                var wanted = f.mTagList.Select(t => t.ToLowerInvariant());
                if (f.mTagSearchOperation == TagSearchOperation.CLUB_TAG_SEARCH_MATCH_ALL ? !wanted.All(tags.Contains) : !wanted.Any(tags.Contains))
                    return false;
            }
            return true;
        }).ToList();
        var total = (uint)clubs.Count;
        var count = f.mMaxResultCount == 0 ? 50 : (int)Math.Min(f.mMaxResultCount, 100);
        return (clubs.Skip((int)f.mOffset).Take(count).ToList(), total);
    }

    public static void UpdateSettings(uint clubId, ClubSettings settings, List<string>? tags)
    {
        using var conn = Open();
        Exec(conn, "UPDATE clubs SET settings = @s" + (tags != null ? ", tags = @t" : "") + " WHERE club_id = @c",
            ("s", SettingsJson(settings)), ("t", string.Join("\n", tags ?? new List<string>())), ("c", (long)clubId));
    }

    public static void Rename(uint clubId, string name)
    {
        using var conn = Open();
        Exec(conn, "UPDATE clubs SET name = @n WHERE club_id = @c", ("n", name), ("c", (long)clubId));
    }

    public static void Disband(uint clubId)
    {
        using var conn = Open();
        Exec(conn, "DELETE FROM club_members WHERE club_id = @c; DELETE FROM club_messages WHERE club_id = @c; " +
                   "DELETE FROM clubs WHERE club_id = @c", ("c", (long)clubId));
        Logger.Info($"Clubs: club {clubId} disbanded");
    }

    // A finished club game: the club's record and last game.
    public static void RecordGame(uint clubId, string result, uint oppoId, string oppoName)
    {
        if (!Enabled || clubId == 0) return;
        using var conn = Open();
        var column = result switch { "W" => "wins", "OTL" => "otl", _ => "losses" };
        Exec(conn, $"UPDATE clubs SET {column} = {column} + 1, last_game_time = @t, last_result = @r, last_oppo = @o, " +
                   "last_oppo_name = @on WHERE club_id = @c",
            ("t", (long)Util.TimeNow()), ("r", result), ("o", (long)oppoId), ("on", oppoName), ("c", (long)clubId));
    }

    private static readonly System.Collections.Concurrent.ConcurrentDictionary<ulong, bool> Recorded = new();

    // A club game's report (each player sends one; the first a player of each club agrees on
    // decides, or with ReportTrust Off the first): the two sides are the teams, each
    // the club most of its players belong to. A game between two different clubs goes on both
    // records; Drop-In and pickup sides record nothing.
    public static void NoteGameReport(ulong gameId, string matchId, ZamboniCommonComponents.Structs.TdfTagged.Report report,
                                      long reporter)
    {
        if (!Enabled || ResultForwarder.Failed(matchId)) return;  // a failed game server voids the game
        // Only the game's own players count, and only for the clubs they are in: the report's
        // club ids and player ids are its sender's word (a lobby of one could record a win over
        // any club).
        var roster = ReportTrust.Players(gameId);
        if (roster == null || !roster.Contains(reporter)) return;
        // A club game says each club's result itself; the player lines carry no score.
        if (report.mTAMR is OsdkClubReport { mClubReports.Count: 2 } clubGame)
        {
            var clubs = clubGame.mClubReports.Select(c => (Id: (uint)(c.Value.mClubId != 0 ? c.Value.mClubId : (long)c.Key), Line: c.Value)).ToList();
            var playing = MembersOf(roster).Select(m => m.ClubId).ToHashSet();
            if (clubs[0].Id == clubs[1].Id || !clubs.All(c => playing.Contains(c.Id)))
            {
                Logger.Info($"club game {gameId}: the report names a club none of the game's players is in; ignored");
                return;
            }
            // The game states no result itself (its flags stay 0): the score decides, and a
            // game that went to overtime (or a shootout) is an overtime loss for the loser.
            var overtime = report.mGameInfoReport.mOVRT != 0 || report.mGameInfoReport.mSHOO != 0;
            if (!ClubsAgree(gameId, reporter, clubs[0].Id, clubs[1].Id, string.Join("|",
                    clubs.OrderBy(c => c.Id).Select(c => $"{c.Id}:{c.Line.mScore}")) + (overtime ? "|OT" : ""))) return;
            if (!Recorded.TryAdd(gameId, true)) return;
            Logger.Info($"club game {gameId}: " + string.Join(" vs ", clubs.Select(c =>
                $"club {c.Id} {c.Line.mScore} (W{c.Line.mWins} L{c.Line.mLosses} OTL{c.Line.mOvertimeLosses})")));
            var named = clubs.Select(c => (c.Id, Name: Get(c.Id)?.mName ?? "", Score: (int)c.Line.mScore, Home: c.Line.mHome != 0)).ToList();
            var home = named.FirstOrDefault(c => c.Home);
            if (home.Id == 0) home = named[0];
            ResultForwarder.ClubGame(matchId, home, named.First(c => c.Id != home.Id), overtime);
            for (var i = 0; i < 2; i++)
            {
                var (club, line) = clubs[i];
                var oppo = clubs[1 - i];
                var result = line.mWins > 0 ? "W" : line.mOvertimeLosses > 0 ? "OTL" : line.mLosses > 0 ? "L" :
                    line.mScore > oppo.Line.mScore ? "W" : overtime ? "OTL" : "L";
                RecordGame(club, result, oppo.Id, Get(oppo.Id)?.mName ?? "");
            }
            return;
        }
        if (report.mPlayerReports == null || report.mPlayerReports.Count < 2) return;
        var sides = report.mPlayerReports.Where(p => roster.Contains((long)p.Key)).GroupBy(p => p.Value.mTEAM).Select(team =>
        {
            var club = MembersOf(team.Select(p => (long)p.Key)).GroupBy(m => m.ClubId)
                .OrderByDescending(g => g.Count()).Select(g => g.Key).FirstOrDefault();
            var line = team.First().Value;
            return (Club: club, Line: line, Score: team.Max(p => p.Value.mSCOR));
        }).ToList();
        if (sides.Count != 2 || sides[0].Club == 0 || sides[1].Club == 0 || sides[0].Club == sides[1].Club) return;
        // Without the club report there is no score to go by: record only a stated result.
        if (sides.All(x => x.Line.mWINS == 0 && x.Line.mLOSS == 0 && x.Line.mOTL == 0 && x.Score == 0)) return;
        if (!ClubsAgree(gameId, reporter, sides[0].Club, sides[1].Club, string.Join("|", sides.OrderBy(x => x.Club)
                .Select(x => $"{x.Club}:{x.Score}:{x.Line.mWINS}{x.Line.mLOSS}{x.Line.mOTL}")))) return;
        if (!Recorded.TryAdd(gameId, true)) return;
        if (Recorded.Count > 1000) Recorded.Clear();

        for (var i = 0; i < 2; i++)
        {
            var (club, line, score) = sides[i];
            var oppo = sides[1 - i];
            var result = line.mWINS > 0 ? "W" : line.mOTL > 0 ? "OTL" : line.mLOSS > 0 ? "L" :
                score > oppo.Score ? "W" : "L";
            RecordGame(club, result, oppo.Club, Get(oppo.Club)?.mName ?? "");
        }
    }

    // Security fix 4 (ReportTrust): whether the result (claim) may count: once a player of each
    // club reported the same one, in Log too (one player's report must not decide a club game).
    private static bool ClubsAgree(ulong gameId, long reporter, uint clubA, uint clubB, string claim)
    {
        if (Program.ZamboniConfig.GameReportTrust == ReportTrustMode.Off) return true;
        var club = MembersOf(new[] { reporter }).Select(m => m.ClubId).FirstOrDefault(c => c == clubA || c == clubB);
        var agreement = club == 0 ? ReportTrust.Agreement.Waiting : ReportTrust.ClubClaim(gameId, club, claim);
        if (club == 0)
            Logger.Info($"game {gameId} (EASHL club game): report from a player of neither club does not count");
        else if (agreement == ReportTrust.Agreement.Disagreed)
            Logger.Info($"game {gameId} (EASHL club game): the clubs' reports disagree; waiting for reports that agree");
        return agreement == ReportTrust.Agreement.Agreed;
    }

    public static (int Wins, int Losses, int Otl) Record(uint clubId) =>
        Query("SELECT wins, losses, otl FROM clubs WHERE club_id = @c", r => (r.GetInt32(0), r.GetInt32(1), r.GetInt32(2)),
            ("c", (long)clubId)).FirstOrDefault();

    public record Standing(uint ClubId, string Name, int Wins, int Losses, int Otl)
    {
        public int Games => Wins + Losses + Otl;
        public int Points => 2 * Wins + Otl;
    }

    // Every club, best first: points (2 a win, 1 an overtime loss), then wins, then the oldest.
    public static List<Standing> Standings() => !Enabled ? new List<Standing>() :
        Query("SELECT club_id, name, wins, losses, otl FROM clubs ORDER BY 2 * wins + otl DESC, wins DESC, club_id",
            r => new Standing((uint)r.GetInt64(0), r.GetString(1), r.GetInt32(2), r.GetInt32(3), r.GetInt32(4)));

    public static (uint Clubs, uint Members) Counts() =>
        Query("SELECT (SELECT count(*) FROM clubs), (SELECT count(*) FROM club_members)",
            r => ((uint)r.GetInt64(0), (uint)r.GetInt64(1))).First();

    // --- members ---

    private static Member ReadMember(NpgsqlDataReader r) =>
        new(r.GetInt64(0), r.GetString(1), (uint)r.GetInt64(2), (MembershipStatus)r.GetInt32(3), (uint)r.GetInt64(4), r.GetString(5));

    private const string MemberColumns = "user_id, name, club_id, status, since, metadata";

    public static Member? MemberOf(long userId) =>
        Query($"SELECT {MemberColumns} FROM club_members WHERE user_id = @u", ReadMember, ("u", userId)).FirstOrDefault();

    public static List<Member> Members(uint clubId) =>
        Query($"SELECT {MemberColumns} FROM club_members WHERE club_id = @c ORDER BY status DESC, since", ReadMember,
            ("c", (long)clubId));

    public static List<Member> MembersOf(IEnumerable<long> userIds) =>
        Query($"SELECT {MemberColumns} FROM club_members WHERE user_id = ANY(@u)", ReadMember, ("u", userIds.ToArray()));

    private static void AddMember(NpgsqlConnection conn, uint clubId, long userId, string name, MembershipStatus status)
    {
        Exec(conn, "INSERT INTO club_members (user_id, name, club_id, status, since) VALUES (@u, @n, @c, @s, @t) " +
                   "ON CONFLICT (user_id) DO UPDATE SET name = @n, club_id = @c, status = @s, since = @t; " +
                   "DELETE FROM club_messages WHERE type = 1 AND sender_id = @u; " +
                   "DELETE FROM club_messages WHERE type = 0 AND receiver_id = @u AND club_id = @c",
            ("u", userId), ("n", name), ("c", (long)clubId), ("s", (int)status), ("t", (long)Util.TimeNow()));
    }

    // A player signing in under a new username (the id stays the same): their club
    // membership and messages show it.
    public static void Renamed(long userId, string name)
    {
        if (!Enabled) return;
        try
        {
            using var conn = Open();
            Exec(conn, "UPDATE club_members SET name = @n WHERE user_id = @u AND name <> @n", ("n", name), ("u", userId));
            Exec(conn, "UPDATE club_messages SET sender_name = @n WHERE sender_id = @u AND sender_name <> @n",
                ("n", name), ("u", userId));
            Exec(conn, "UPDATE club_messages SET receiver_name = @n WHERE receiver_id = @u AND receiver_name <> @n",
                ("n", name), ("u", userId));
        }
        catch (Exception e)
        {
            Logger.Warn($"Clubs: couldn't update {name}'s name: {e.Message}");
        }
    }

    public static void AddMember(uint clubId, long userId, string name)
    {
        using var conn = Open();
        AddMember(conn, clubId, userId, name, MembershipStatus.CLUBS_MEMBER);
        Logger.Info($"Clubs: {name} joined club {clubId}");
    }

    public static void RemoveMember(uint clubId, long userId)
    {
        using var conn = Open();
        Exec(conn, "DELETE FROM club_members WHERE user_id = @u AND club_id = @c", ("u", userId), ("c", (long)clubId));
    }

    public static void SetStatus(uint clubId, long userId, MembershipStatus status)
    {
        using var conn = Open();
        Exec(conn, "UPDATE club_members SET status = @s WHERE user_id = @u AND club_id = @c",
            ("s", (int)status), ("u", userId), ("c", (long)clubId));
    }

    public static void SetMemberMetadata(long userId, SortedDictionary<string, string>? metadata)
    {
        using var conn = Open();
        Exec(conn, "UPDATE club_members SET metadata = @m WHERE user_id = @u",
            ("m", JsonSerializer.Serialize(metadata ?? new SortedDictionary<string, string>())), ("u", userId));
    }

    // Read with the member (MemberColumns): a roster of 50 was 50 more queries.
    public static SortedDictionary<string, string> MemberMetadata(Member m) =>
        JsonSerializer.Deserialize<SortedDictionary<string, string>>(m.Metadata) ?? new SortedDictionary<string, string>();

    public static int OnlineMembers(uint clubId) =>
        ServerManager.GetServerPlayers().Values.Count(p => OnlineClub.TryGetValue(p.UserIdentification.mBlazeId, out var c) && c == clubId);

    // Who is in which club, for the players online (kept as they log in, join and leave).
    public static readonly System.Collections.Concurrent.ConcurrentDictionary<long, uint> OnlineClub = new();

    // --- invitations and petitions ---

    private static Message ReadMessage(NpgsqlDataReader r) =>
        new((uint)r.GetInt64(0), (MessageType)r.GetInt32(1), (uint)r.GetInt64(2), r.IsDBNull(3) ? "" : r.GetString(3),
            r.GetInt64(4), r.GetString(5), r.GetInt64(6), r.GetString(7), (uint)r.GetInt64(8));

    private const string MessageColumns =
        "m.message_id, m.type, m.club_id, c.name, m.sender_id, m.sender_name, m.receiver_id, m.receiver_name, m.time";

    public static List<Message> Messages(string where, params (string, object)[] args) =>
        Query($"SELECT {MessageColumns} FROM club_messages m LEFT JOIN clubs c ON c.club_id = m.club_id WHERE {where} " +
              "ORDER BY m.time DESC", ReadMessage, args);

    public static Message? GetMessage(uint id) => Messages("m.message_id = @i", ("i", (long)id)).FirstOrDefault();

    public static uint Send(MessageType type, uint clubId, long senderId, string senderName, long receiverId, string receiverName)
    {
        using var conn = Open();
        using var cmd = Command(conn,
            "INSERT INTO club_messages (type, club_id, sender_id, sender_name, receiver_id, receiver_name, time) " +
            "VALUES (@y, @c, @s, @sn, @r, @rn, @t) RETURNING message_id",
            ("y", (int)type), ("c", (long)clubId), ("s", senderId), ("sn", senderName), ("r", receiverId), ("rn", receiverName),
            ("t", (long)Util.TimeNow()));
        return (uint)(long)cmd.ExecuteScalar()!;
    }

    public static void DeleteMessage(uint id)
    {
        using var conn = Open();
        Exec(conn, "DELETE FROM club_messages WHERE message_id = @i", ("i", (long)id));
    }

    public static ClubMessage ToBlaze(Message m) => new()
    {
        mClubId = m.ClubId, mClubName = m.ClubName, mMessageId = m.Id, mMessageType = m.Type,
        mSenderId = m.SenderId, mSenderPersona = m.SenderName, mReceiverId = m.ReceiverId, mReceiverPersona = m.ReceiverName,
        mTimeSent = m.Time
    };
}
