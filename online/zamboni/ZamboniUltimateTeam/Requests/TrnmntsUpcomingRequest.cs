using Tdf;

namespace ZamboniUltimateTeam.Requests;

[TdfStruct]
public struct TrnmntsUpcomingRequest
{
    [TdfMember("NUMT")]
    public uint mNumTournaments;

    [TdfMember("UID")]
    public long mUserId;
}
