using System.Text.Json;
using Blaze3SDK;
using BlazeCommon;
using NLog;
using Tdf;
using static ZamboniCommonComponents.Bases.SportsSeasonsComponentBase;

namespace Zamboni3.Components.Blaze;

// Hockey Ultimate Team Online Seasons (the game's SportsSeasons component, 2070): ten
// divisions of ten-game seasons; enough points hold a division, more promote, the most
// win its title. ZamboniCommonComponents only has a stub (no replies); the messages here
// are NHL Legacy's (their members read from the game's TDF tables). A club's record is a
// user setting ("HutSeason").
internal class SportsSeasonsComponent : BlazeServerComponent<SportsSeasonsComponentCommand,
    SportsSeasonsComponentNotification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public const int SeasonId = 1;
    public const int GamesPerSeason = 10;
    public const int Divisions = 10;
    public const int PointsWin = 2, PointsOvertimeLoss = 1, PointsTie = 1, PointsLoss = 0;
    public const string SettingKey = "HutSeason";

    public SportsSeasonsComponent() : base(ZamboniCommonComponents.Bases.SportsSeasonsComponentBase.Id, ZamboniCommonComponents.Bases.SportsSeasonsComponentBase.Name)
    {
    }

    // Division 1 is the top. Points (of the season's 20) to stay, to go up, to win the title;
    // coins for each (more in the higher divisions).
    public static Division DivisionOf(int id) => new()
    {
        mId = id,
        mName = $"Division {id}",
        mShortName = $"Div {id}",
        mAbbreviation = $"D{id}",
        mSortName = $"{id:00}",
        mGroupId = 1,
        mCupId = 0,
        mNextId = id > 1 ? id - 1 : 0,
        mPreviousId = id < Divisions ? id + 1 : 0,
        mHoldPoints = id == Divisions ? 0 : 8,
        mPromotionPoints = id == 1 ? 0 : 12,
        mTitlePoints = 16,
        mLastTitle = id == 1,
        mRewardHold = 500 + (Divisions - id) * 100,
        mRewardPromotion = 1000 + (Divisions - id) * 150,
        mRewardTitle = 2000 + (Divisions - id) * 250,
        mRewardRelegation = 0,
    };

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.getSeasonConfig)]
    public Task<SeasonConfig> GetSeasonConfigAsync(SeasonConfigRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new SeasonConfig
        {
            mSeasonId = SeasonId,
            mMemberType = 0,
            mMaxGames = GamesPerSeason,
            mMatchesPerGame = 1,
            mPointsWin = PointsWin,
            mPointsOvertimeLoss = PointsOvertimeLoss,
            mPointsTie = PointsTie,
            mPointsLoss = PointsLoss,
            mDivisions = Enumerable.Range(1, Divisions).Select(DivisionOf).ToList(),
            mGroups = new List<DivisionGroup> { new() { mId = 1, mName = "Hockey Ultimate Team" } },
            mCups = new List<DivisionGroup>(),
            mTrophies = new List<SeasonTrophy>(),
        });
    }

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.getCurrentSeasonInfo)]
    public async Task<CurrentSeasonInfo> GetCurrentSeasonInfoAsync(SeasonMemberRequest request, BlazeRpcContext context)
    {
        if (ClubRecord(request) is { } club) return club.Info();
        var record = await Load(MemberId(request, context));
        return record.Info();
    }

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.getOverallSeasonInfo)]
    public async Task<CurrentSeasonInfo> GetOverallSeasonInfoAsync(SeasonMemberRequest request, BlazeRpcContext context)
    {
        if (ClubRecord(request) is { } club) return club.Info();
        var record = await Load(MemberId(request, context));
        return record.Info();
    }

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.getRecentGames)]
    public Task<RecentGames> GetRecentGamesAsync(SeasonMemberRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new RecentGames { mGames = new List<RecentGame>() });
    }

    // How many clubs each division holds: the Leaderboards item's World Table draws it (the
    // hub asks for it too). Every HUT club counts, one with no season game yet in the bottom
    // division, where it starts.
    [BlazeCommand((ushort)SportsSeasonsComponentCommand.getDivisionSizes)]
    public async Task<DivisionSizes> GetDivisionSizesAsync(DivisionSizesRequest request, BlazeRpcContext context)
    {
        var sizes = new SortedDictionary<int, int>();
        for (var id = 1; id <= Divisions; ++id) sizes[id] = 0;
        foreach (var club in await Standings())
            if (sizes.ContainsKey(club.Season.Division)) sizes[club.Season.Division]++;
        return new DivisionSizes { mDivisionSizes = sizes };
    }

    // A HUT club in the standings: its name, this season's record and its all-time one.
    public record Standing(long UserId, string Name, Record Season, int Wins, int Losses, int OvertimeLosses);

    // Every HUT club (hut_gamer_info: made at its first visit), best first: the top division
    // first, then season points, goal difference and all-time wins.
    public static async Task<List<Standing>> Standings()
    {
        var all = new List<Standing>();
        if (!Program.Database.isEnabled) return all;
        var seasons = new Dictionary<long, Record>();
        foreach (var (userId, json) in await Database.GetUserSettingForAll(SettingKey))
        {
            try
            {
                if (JsonSerializer.Deserialize<Record>(json) is { } record) seasons[userId] = record;
            }
            catch (JsonException)
            {
            }
        }
        try
        {
            await using var conn = new Npgsql.NpgsqlConnection(Database.ConnectionString);
            await conn.OpenAsync();
            // hut_general_info.stats: index 8 wins, 9 losses, 10 OTL (HutHelper.IncrementGeneralInfo;
            // SQL arrays count from 1).
            await using var cmd = new Npgsql.NpgsqlCommand(
                "SELECT g.user_id, COALESCE(NULLIF(g.team_name, ''), g.user_id::text), " +
                "COALESCE(i.stats[9], 0), COALESCE(i.stats[10], 0), COALESCE(i.stats[11], 0) " +
                "FROM hut_gamer_info g LEFT JOIN hut_general_info i ON i.user_id = g.user_id", conn);
            await using var reader = await cmd.ExecuteReaderAsync();
            while (await reader.ReadAsync())
            {
                var id = reader.GetInt64(0);
                all.Add(new Standing(id, reader.GetString(1), seasons.GetValueOrDefault(id) ?? new Record(),
                    reader.GetInt32(2), reader.GetInt32(3), reader.GetInt32(4)));
            }
        }
        catch (Npgsql.PostgresException e) when (e.SqlState == "42P01")
        {
            // HUT's tables are not there (Hockey Ultimate Team off): no clubs.
        }
        return all.OrderBy(c => c.Season.Division).ThenByDescending(c => c.Season.Points)
            .ThenByDescending(c => c.Season.GoalsFor - c.Season.GoalsAgainst).ThenByDescending(c => c.Wins)
            .ThenBy(c => c.UserId).ToList();
    }

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.registerMember)]
    public Task<NullStruct> RegisterMemberAsync(NullStruct request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.deregisterMember)]
    public Task<NullStruct> DeregisterMemberAsync(NullStruct request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)SportsSeasonsComponentCommand.reportGameResult)]
    public Task<NullStruct> ReportGameResultAsync(NullStruct request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    // A season game's goals, from its HUT game report (which comes before the result), by
    // the club's Blaze id.
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<long, (int For, int Against)> Goals = new();

    // only: the one player whose goals the report may note (its reporter, ReportTrust Enforce).
    public static void NoteScores(IEnumerable<(long BlazeId, int Score)> lines, long? only = null)
    {
        var all = lines.ToList();
        if (all.Count != 2) return;
        if (only == null || only == all[0].BlazeId) Goals[all[0].BlazeId] = (all[0].Score, all[1].Score);
        if (only == null || only == all[1].BlazeId) Goals[all[1].BlazeId] = (all[1].Score, all[0].Score);
    }

    // A season game's result (ZamboniUltimateTeam's MatchResult: won 1, lost 2, a draw 4).
    // The tenth game ends the season: enough points hold the division (more go up, the
    // most win its title, too few go down), with that many coins.
    public static async Task RecordResult(long userId, int matchResult)
    {
        var record = await Load(userId);
        switch (matchResult)
        {
            case 1 or 3: record.Wins++; break;
            case 2 or 5: record.Losses++; break;
            case 4: record.OvertimeLosses++; break;
            default: return;
        }
        if (Goals.TryRemove(userId, out var goals))
        {
            record.GoalsFor += goals.For;
            record.GoalsAgainst += goals.Against;
        }
        var reward = 0;
        if (record.Games >= GamesPerSeason)
        {
            var division = DivisionOf(record.Division);
            var points = record.Points;
            var next = record.Division;
            if (points >= division.mTitlePoints) reward = division.mRewardTitle;
            if (division.mPromotionPoints > 0 && points >= division.mPromotionPoints)
            {
                next = record.Division - 1;
                reward = Math.Max(reward, division.mRewardPromotion);
            }
            else if (points >= division.mHoldPoints) reward = Math.Max(reward, division.mRewardHold);
            else if (record.Division < Divisions) next = record.Division + 1;
            record = new Record
            {
                Season = record.Season + 1, Division = next,
                PrevSeason = record.Season, PrevDivision = record.Division, PrevPoints = points,
                PrevWins = record.Wins, PrevLosses = record.Losses,
                PrevOvertimeLosses = record.OvertimeLosses, PrevTies = record.Ties,
            };
        }
        await Save(userId, record);
        if (reward > 0) await ZamboniUltimateTeam.HutHelper.Deposit(userId, reward);
        Logger.Info($"HUT season: {userId} {(reward > 0 ? $"season over, {reward} coins, " : "")}" +
                    $"season {record.Season} division {record.Division} {record.Wins}-{record.Losses}-{record.OvertimeLosses}");
    }

    // EASHL asks for a club by its club id (HUT by the player's Blaze id): the club's record.
    private static Record? ClubRecord(SeasonMemberRequest request)
    {
        if (request.mMemberId <= 0 || request.mMemberId > uint.MaxValue || Clubs.Get((uint)request.mMemberId) == null)
            return null;
        var (wins, losses, otl) = Clubs.Record((uint)request.mMemberId);
        return new Record { Wins = wins, Losses = losses, OvertimeLosses = otl };
    }

    private static long MemberId(SeasonMemberRequest request, BlazeRpcContext context) =>
        request.mMemberId != 0
            ? request.mMemberId
            : ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)?.UserIdentification.mBlazeId ?? 0;

    // A club's season: the current one's games and goals, and how the last one ended.
    public class Record
    {
        public int Season { get; set; } = 1;
        public int Division { get; set; } = Divisions;
        public int Wins { get; set; }
        public int Losses { get; set; }
        public int OvertimeLosses { get; set; }
        public int Ties { get; set; }
        public int GoalsFor { get; set; }
        public int GoalsAgainst { get; set; }
        public int PrevSeason { get; set; }
        public int PrevWins { get; set; }
        public int PrevLosses { get; set; }
        public int PrevOvertimeLosses { get; set; }
        public int PrevTies { get; set; }
        public int PrevPoints { get; set; }
        public int PrevDivision { get; set; }

        public int Games => Wins + Losses + OvertimeLosses + Ties;
        public int Points => Wins * PointsWin + OvertimeLosses * PointsOvertimeLoss + Ties * PointsTie + Losses * PointsLoss;

        public CurrentSeasonInfo Info() => new()
        {
            mSeason = Season,
            mDivision = Division,
            mWins = Wins,
            mLosses = Losses,
            mOvertimeLosses = OvertimeLosses,
            mTies = Ties,
            mGamesPlayed = Games,
            mGoalsFor = GoalsFor,
            mGoalsAgainst = GoalsAgainst,
            mSeasonPoints = Points,
            mRankingPoints = Points,
            mPrevSeason = PrevSeason,
            mPrevWins = PrevWins,
            mPrevLosses = PrevLosses,
            mPrevOvertimeLosses = PrevOvertimeLosses,
            mPrevTies = PrevTies,
            mPrevPoints = PrevPoints,
            mPrevPlayoffPoints = 0,
        };
    }

    public static async Task<Record> Load(long userId)
    {
        if (userId == 0 || !Program.Database.isEnabled) return new Record();
        var json = await Database.GetUserSetting(userId, SettingKey);
        try
        {
            return string.IsNullOrEmpty(json) ? new Record() : JsonSerializer.Deserialize<Record>(json) ?? new Record();
        }
        catch (JsonException)
        {
            return new Record();
        }
    }

    public static Task Save(long userId, Record record) =>
        userId == 0 || !Program.Database.isEnabled
            ? Task.CompletedTask
            : Database.SetUserSetting(userId, SettingKey, JsonSerializer.Serialize(record));

    public override Type GetCommandRequestType(SportsSeasonsComponentCommand command) => command switch
    {
        SportsSeasonsComponentCommand.getSeasonConfig => typeof(SeasonConfigRequest),
        SportsSeasonsComponentCommand.getCurrentSeasonInfo => typeof(SeasonMemberRequest),
        SportsSeasonsComponentCommand.getOverallSeasonInfo => typeof(SeasonMemberRequest),
        SportsSeasonsComponentCommand.getRecentGames => typeof(SeasonMemberRequest),
        SportsSeasonsComponentCommand.getDivisionSizes => typeof(DivisionSizesRequest),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandResponseType(SportsSeasonsComponentCommand command) => command switch
    {
        SportsSeasonsComponentCommand.getSeasonConfig => typeof(SeasonConfig),
        SportsSeasonsComponentCommand.getCurrentSeasonInfo => typeof(CurrentSeasonInfo),
        SportsSeasonsComponentCommand.getOverallSeasonInfo => typeof(CurrentSeasonInfo),
        SportsSeasonsComponentCommand.getRecentGames => typeof(RecentGames),
        SportsSeasonsComponentCommand.getDivisionSizes => typeof(DivisionSizes),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandErrorResponseType(SportsSeasonsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(SportsSeasonsComponentNotification notification) => typeof(NullStruct);
}

[TdfStruct]
public struct SeasonConfigRequest
{
    [TdfMember("SEAS")] public int mSeason;
}

[TdfStruct]
public struct SeasonMemberRequest
{
    [TdfMember("MID")] public long mMemberId;  // the club (its Blaze id)
    [TdfMember("SEAS")] public int mSeason;
}

[TdfStruct]
public struct CurrentSeasonInfo
{
    [TdfMember("CDIV")] public int mDivision;
    [TdfMember("GA")] public int mGoalsAgainst;
    [TdfMember("GL")] public int mGoalsFor;
    [TdfMember("GP")] public int mGamesPlayed;
    [TdfMember("LOSS")] public int mLosses;
    [TdfMember("OTL")] public int mOvertimeLosses;
    [TdfMember("PLOS")] public int mPrevLosses;
    [TdfMember("POTL")] public int mPrevOvertimeLosses;
    [TdfMember("PPPT")] public int mPrevPlayoffPoints;
    [TdfMember("PPTS")] public int mPrevPoints;
    [TdfMember("PSEA")] public int mPrevSeason;
    [TdfMember("PTIE")] public int mPrevTies;
    [TdfMember("PWIN")] public int mPrevWins;
    [TdfMember("RPTS")] public int mRankingPoints;
    [TdfMember("SEA")] public int mSeason;
    [TdfMember("SPTS")] public int mSeasonPoints;
    [TdfMember("TIE")] public int mTies;
    [TdfMember("WIN")] public int mWins;
}

[TdfStruct]
public struct Division
{
    [TdfMember("ABBR")] public string mAbbreviation;
    [TdfMember("CID")] public int mCupId;
    [TdfMember("DID")] public int mId;
    [TdfMember("DNAM")] public string mName;
    [TdfMember("GID")] public int mGroupId;
    [TdfMember("HPTS")] public int mHoldPoints;
    [TdfMember("LTIT")] public bool mLastTitle;
    [TdfMember("NDID")] public int mNextId;
    [TdfMember("PDID")] public int mPreviousId;
    [TdfMember("PPTS")] public int mPromotionPoints;
    [TdfMember("RWTH")] public int mRewardHold;
    [TdfMember("RWTP")] public int mRewardPromotion;
    [TdfMember("RWTR")] public int mRewardRelegation;
    [TdfMember("RWTT")] public int mRewardTitle;
    [TdfMember("SNAM")] public string mShortName;
    [TdfMember("SORN")] public string mSortName;
    [TdfMember("TPTS")] public int mTitlePoints;
}

// A division group, and a cup (the same members).
[TdfStruct]
public struct DivisionGroup
{
    [TdfMember("ASS")] public int mAssetId;
    [TdfMember("COL")] public int mColor;
    [TdfMember("ID")] public int mId;
    [TdfMember("NAM")] public string mName;
}

[TdfStruct]
public struct SeasonTrophy
{
    [TdfMember("ASS")] public int mAssetId;
    [TdfMember("DESC")] public string mDescription;
    [TdfMember("ID")] public int mId;
    [TdfMember("NAM")] public string mName;
    [TdfMember("PRIO")] public int mPriority;
    [TdfMember("STAT")] public string mStatus;
}

[TdfStruct]
public struct SeasonConfig
{
    [TdfMember("CUPL")] public List<DivisionGroup> mCups;
    [TdfMember("DIVL")] public List<Division> mDivisions;
    [TdfMember("GRPL")] public List<DivisionGroup> mGroups;
    [TdfMember("LASS")] public int mLeagueAssetId;
    [TdfMember("LSID")] public uint mLeagueSeasonId;
    [TdfMember("MGMS")] public int mMaxGames;
    [TdfMember("MPG")] public int mMatchesPerGame;
    [TdfMember("MTYP")] public int mMemberType;
    [TdfMember("NRCT")] public int mRecentCount;
    [TdfMember("PTSL")] public int mPointsLoss;
    [TdfMember("PTSO")] public int mPointsOvertimeLoss;
    [TdfMember("PTST")] public int mPointsTie;
    [TdfMember("PTSW")] public int mPointsWin;
    [TdfMember("RTHR")] public int mRelegationThreshold;
    [TdfMember("SID")] public int mSeasonId;
    [TdfMember("TRCT")] public bool mTrackCups;
    [TdfMember("TROL")] public List<SeasonTrophy> mTrophies;
    [TdfMember("ULA")] public bool mUseLeagueAsset;
    [TdfMember("UREW")] public bool mUseRewards;
}

// GetDivisionSizesRequest / Response (the game's member tables at 0x82161BEC, 0x82161BF8).
[TdfStruct]
public struct DivisionSizesRequest
{
    [TdfMember("SID")] public int mSeasonId;
}

[TdfStruct]
public struct DivisionSizes
{
    [TdfMember("DMAP")] public SortedDictionary<int, int> mDivisionSizes;  // division id -> clubs
}

// GAML is a list of RecentGame structs (guest response table 0x82161BE0, RecentGame 0x83A75000);
// an int list, even empty, carries the wrong element type on the wire.
[TdfStruct]
public struct RecentGames
{
    [TdfMember("GAML")] public List<RecentGame> mGames;
}

[TdfStruct]
public struct RecentGame
{
    [TdfMember("GRES")] public int mResult;
    [TdfMember("OID")] public long mOpponentId;
    [TdfMember("SCO")] public string mScore;
}
