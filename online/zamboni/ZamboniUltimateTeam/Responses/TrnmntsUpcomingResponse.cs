using Tdf;
using ZamboniUltimateTeam.Structs;

namespace ZamboniUltimateTeam.Responses;

// NHL Legacy's live tournaments to come (none run here).
[TdfStruct]
public struct TrnmntsUpcomingResponse
{
    [TdfMember("TNLT")]
    public List<UpcomingTournament> mTournaments;
}
