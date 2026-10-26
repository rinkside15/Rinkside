using System.Text;
using Blaze3SDK.Blaze.Stats;
using Blaze3SDK.Components;
using BlazeCommon;
using Tdf;

namespace Zamboni3.Components.Blaze;

internal class StatsComponent : StatsComponentBase.Server
{
    // Community > Leaderboards: one board, every account by Elo rating (the match
    // server's, the same as the website's), with its record.
    private const string Folder = "main";
    private const string Board = "RinkSide_Elo";
    private const int BoardId = 1;

    public override Task<KeyScopes> GetKeyScopesMapAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new KeyScopes());
    }

    public override Task<StatGroupList> GetStatGroupListAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new StatGroupList());
    }

    // The tree comes as notifications after the (empty) answer: the folder, then its board.
    public override Task<NullStruct> GetLeaderboardTreeAsyncAsync(GetLeaderboardTreeRequest request, BlazeRpcContext context)
    {
        var connection = context.BlazeConnection;
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            await NotifyGetLeaderboardTreeNotificationAsync(connection, new LeaderboardTreeNode
            {
                mNodeId = 1, mNodeName = Folder, mRootName = Folder, mShortDesc = "RinkSide",
                mFirstChild = 2, mNext2Last = 2, mLastNode = false
            });
            await NotifyGetLeaderboardTreeNotificationAsync(connection, new LeaderboardTreeNode
            {
                mNodeId = 2, mNodeName = Board, mRootName = Folder, mShortDesc = "Elo rating",
                mFirstChild = 0, mNext2Last = 0, mLastNode = true
            });
        });
        return Task.FromResult(new NullStruct());
    }

    // mKind is the column kind the game's leaderboard adaptor knows ("~num", "~nam", ...);
    // mMetadata is "alignment|width" (the adaptor splits it at "|").
    private static StatDescSummary Column(string name, string desc, string kind = "~num", int width = 62,
                                          string align = "center") => new()
    {
        mName = name, mShortDesc = desc, mLongDesc = desc, mCategory = "RinkSide", mDefaultValue = "0",
        mFormat = "%d", mKind = kind, mMetadata = $"{align}|{width}", mType = 0
    };

    public override async Task<LeaderboardGroupResponse> GetLeaderboardGroupAsync(LeaderboardGroupRequest request, BlazeRpcContext context)
    {
        var players = await MatchServerClient.Players();
        return new LeaderboardGroupResponse
        {
            mBoardName = Board, mName = "RinkSide Elo", mDesc = "Elo rating", mMetadata = "",
            mStatName = "rating", mAscending = false, mLeaderboardSize = players.Count,
            mEntityType = new BlazeObjectType(0x7802, 1),
            mKeyScopeNameValueListMap = new SortedDictionary<string, ScopeValues>(),
            mStatKeyColumns = new List<StatDescSummary>
            {
                Column("rank", "#", "~rnk", 50), Column("name", "Player", "~nam", 170, "left"),
                Column("tier", "Rank", "~nam", 120, "left"),
                Column("rating", "Elo"), Column("wins", "W"), Column("losses", "L"),
                Column("draws", "D"), Column("games", "GP")
            }
        };
    }

    // An online player's own id; otherwise a stable one made from the name.
    private static long EntityId(string name)
    {
        var online = ServerManager.GetServerPlayerByName(name);
        if (online != null) return online.UserIdentification.mBlazeId;
        uint hash = 2166136261;
        foreach (var b in Encoding.UTF8.GetBytes(name.ToLowerInvariant())) hash = (hash ^ b) * 16777619;
        return 0x0001_0000_0000_0000L | hash;
    }

    private static LeaderboardStatValuesRow Row(MatchServerClient.PlayerRecord p, int rank) => new()
    {
        mEntityId = EntityId(p.Name), mEntityName = p.Name, mRank = rank,
        mRankedStat = p.Rating.ToString(),
        // The leaderboard's player card (src/branding_assets.cpp, WithRankCard) reads cells by
        // position: keep this order.
        mOtherStats = new List<string>
        {
            rank.ToString(), p.Name, p.Rank, p.Rating.ToString(), p.Wins.ToString(), p.Losses.ToString(), p.Draws.ToString(), p.Games.ToString()
        },
        mOtherRawStats = new List<StatRawValue>()
    };

    private static LeaderboardStatValues Rows(List<MatchServerClient.PlayerRecord> players, int first, int count)
    {
        first = Math.Clamp(first, 0, players.Count);
        count = Math.Clamp(count <= 0 ? 50 : count, 0, players.Count - first);
        return new LeaderboardStatValues
        {
            mRows = players.Skip(first).Take(count).Select((p, i) => Row(p, first + i + 1)).ToList()
        };
    }

    public override async Task<LeaderboardStatValues> GetLeaderboardAsync(LeaderboardStatsRequest request, BlazeRpcContext context)
    {
        // Ranks start at 1 (0 also means the top).
        return Rows(await MatchServerClient.Players(), Math.Max(0, request.mRankStart - 1), request.mCount);
    }

    public override async Task<LeaderboardStatValues> GetCenteredLeaderboardAsync(CenteredLeaderboardStatsRequest request, BlazeRpcContext context)
    {
        var players = await MatchServerClient.Players();
        var at = players.FindIndex(p => EntityId(p.Name) == request.mCenter);
        if (at < 0) at = 0;
        var count = request.mCount <= 0 ? 10 : request.mCount;
        return Rows(players, Math.Max(0, at - count / 2), count);
    }

    public override async Task<LeaderboardStatValues> GetFilteredLeaderboardAsync(FilteredLeaderboardStatsRequest request, BlazeRpcContext context)
    {
        var players = await MatchServerClient.Players();
        var ids = request.mListOfIds?.ToHashSet() ?? new HashSet<long>();
        return new LeaderboardStatValues
        {
            mRows = players.Select((p, i) => (p, i)).Where(x => ids.Contains(EntityId(x.p.Name)))
                .Select(x => Row(x.p, x.i + 1)).ToList()
        };
    }
}
