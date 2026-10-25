using Tdf;

namespace ZamboniUltimateTeam.Structs;

// A store folder (a tab of the Hockey Shop): its packs name it in their FOLD.
[TdfStruct]
public struct StoreFolder
{
    [TdfMember("DESC")]
    public string mDescription;

    [TdfMember("ID")]
    public byte mId;

    [TdfMember("NAME")]
    public string mName;

    [TdfMember("ORDR")]
    public byte mOrder;
}
