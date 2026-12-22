using Blaze3SDK.Blaze.Example;
using Tdf;

namespace ZamboniUltimateTeam.Responses;

[TdfStruct]
public struct LoginResponse
{
    [TdfMember("ABBR")] 
    public string mTeamAbbreviation;

    [TdfMember("BNUS")] 
    public byte mBonusAwarded;

    // The days of the daily reward received so far (1-7): the HUT REWARDS popup lights that day's
    // card and dims the ones before it. 0 lights none.
    [TdfMember("COND")]
    public ushort mConsecutiveDays;

    [TdfMember("CVER")]
    public List<int> mCVER;

    // Not 0 when this login paid the daily reward (its day, 1-7): the hub shows its HUT REWARDS
    // popup (HutDailyReward). 0: no popup.
    [TdfMember("DLRW")]
    public ushort mDailyRewardDay;

    [TdfMember("DRRC")] 
    public short mDRRC;
    
    [TdfMember("DRRL")] 
    public short mDRRL;
    
    [TdfMember("DRRO")] 
    public short mDRRO;
    
    [TdfMember("DRRW")] 
    public short mDRRW;
    
    [TdfMember("NAME")] 
    public string mTeamName;

    [TdfMember("RWRD")] 
    public short mRewardType;
    
    [TdfMember("TNOW")] 
    public int mRewardValue;
    
    [TdfMember("TRBS")] 
    public int mTRBS;
    
    [TdfMember("UID")] 
    public ulong mUserId;
}