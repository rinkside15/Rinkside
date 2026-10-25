using Tdf;

namespace ZamboniUltimateTeam.Structs;

// The pack of the store as NHL Legacy's client reads it (its TDF: names, art and folder
// beside the NHL 12 fields).
[TdfStruct]
public struct StorePackTypeData
{
    [TdfMember("ARTD")]
    public ushort mArtId;

    [TdfMember("ASID")]
    public uint mAssetId;

    [TdfMember("ATTR")] 
    public StorePackAttribute mAttributes;

    [TdfMember("AVL")] 
    public StorePackAvailability mAvailability;

    [TdfMember("CAT")]
    public byte mCategory;

    [TdfMember("CCST")] 
    public int mCoinCost;

    [TdfMember("DCEX")]
    public string mDescriptionExtra;

    [TdfMember("DIME")]
    public string mDimensions;

    [TdfMember("DISC")]
    public byte mDiscount;

    [TdfMember("DSCR")]
    public string mDescription;

    [TdfMember("END")] 
    public uint mEndDate;

    [TdfMember("ENT")]
    public ulong mEntitlement;

    [TdfMember("FOLD")]
    public byte mFolder;

    [TdfMember("ID")] 
    public StorePackId mId;

    [TdfMember("JPID")]
    public short mJumboPackId;

    [TdfMember("NAME")]
    public string mName;

    [TdfMember("OVID")]
    public short mOverrideId;

    [TdfMember("PID")]
    public short mPackId;

    [TdfMember("PREM")]
    public byte mPremium;

    [TdfMember("PTID")]
    public short mPackTypeId;

    [TdfMember("QTY")] 
    public int mQuantity;

    [TdfMember("RWD")]
    public byte mReward;

    [TdfMember("SLTP")] 
    public StoreSaleType mSaleType;

    [TdfMember("STRT")] 
    public uint mStartDate;
    
    [TdfMember("STTE")] 
    public StorePackState mState;

    [TdfMember("UOPD")]
    public byte mUnopened;

    [TdfMember("UPCM")]
    public byte mUpcoming;

    [TdfMember("UPDT")]
    public uint mUpdated;
}
