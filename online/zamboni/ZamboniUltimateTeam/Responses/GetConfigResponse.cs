using Tdf;

namespace ZamboniUltimateTeam.Responses;

[TdfStruct]
public struct GetConfigResponse
{
    // CFGL (guest member table 0x8210E30C, sub_82FCD8C0): up to 144 64-bit entries. The server
    // used to send GCFL, which the client does not read, so its whole config stayed 0.
    [TdfMember("CFGL")]
    public List<long> mConfigList;
}
