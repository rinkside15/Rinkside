using Tdf;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam.Responses;

[TdfStruct]
public struct StoreGetPackTypesResponse
{
    [TdfMember("FLDS")]
    public List<StoreFolder> mFolders;

    [TdfMember("FRPK")] 
    public short mFreePack;
    
    [TdfMember("PTPS")] 
    public List<StorePackTypeData> mPackTypeList;
    
    [TdfMember("SVTM")] 
    public uint mServerTime;
    
}
