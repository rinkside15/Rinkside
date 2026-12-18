using Tdf;

namespace ZamboniUltimateTeam.Responses;

// The extra rewards of a season game (guest GetGameRewardsResponse, member table 0x82110198):
// a consumable and a pack, by id; 0 = none.
[TdfStruct]
public struct GetGameRewardsResponse
{
    [TdfMember("CONS")]
    public ushort mConsumable;

    [TdfMember("GMID")]
    public ulong mGameId;

    [TdfMember("PKID")]
    public ushort mPackId;
}
