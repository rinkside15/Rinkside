using Tdf;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam.Responses;

[TdfStruct]
public struct SetSpecialRewardResponse
{
    // The coins given: Extras > Redeem Coin Reward takes them off the balance it sent.
    [TdfMember("COIN")]
    public int mCoins;

    [TdfMember("RET")] 
    public int mRET;
    
}