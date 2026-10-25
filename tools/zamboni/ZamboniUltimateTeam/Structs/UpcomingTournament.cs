using Tdf;

namespace ZamboniUltimateTeam.Structs;

[TdfStruct]
public struct UpcomingTournament
{
    [TdfMember("TID")]
    public uint mTournamentId;

    [TdfMember("NAME")]
    public string mName;
}
