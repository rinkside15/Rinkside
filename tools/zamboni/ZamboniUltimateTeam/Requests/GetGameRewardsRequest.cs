using Tdf;

namespace ZamboniUltimateTeam.Requests;

// getGameRewards (1101): the HUT Online Seasons post-game screen asks it once the club's season
// has loaded (guest Blaze::CardHouse::GetGameRewardsRequest, member table 0x82110178).
[TdfStruct]
public struct GetGameRewardsRequest
{
    [TdfMember("GMID")]
    public ulong mGameId;

    [TdfMember("UID")]
    public long mUserId;
}
