using Blaze3SDK;
using BlazeCommon;
using Tdf;
using ZamboniCommonComponents.Requests;
using static ZamboniCommonComponents.Bases.OSDKTournamentsComponentBase;

namespace Zamboni3.Components.Blaze;

// OSDK tournaments (2271), which a HUT game asks about when it ends: ZamboniCommonComponents
// only has a stub (no reply). No online tournament runs, so a club is in none.
internal class OsdkTournamentsComponent : BlazeServerComponent<OSDKTournamentsComponentCommand,
    OSDKTournamentsComponentNotification, Blaze3RpcError>
{
    public OsdkTournamentsComponent() : base(ZamboniCommonComponents.Bases.OSDKTournamentsComponentBase.Id,
        ZamboniCommonComponents.Bases.OSDKTournamentsComponentBase.Name)
    {
    }

    [BlazeCommand((ushort)OSDKTournamentsComponentCommand.getMyTournamentDetails)]
    public Task<MyTournamentDetails> GetMyTournamentDetailsAsync(GetMyTournamentDetailsRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new MyTournamentDetails
        {
            mActive = false,
            mAttribute = "",
            mTree = new List<NullStruct>(),
        });
    }

    public override Type GetCommandRequestType(OSDKTournamentsComponentCommand command) => command switch
    {
        OSDKTournamentsComponentCommand.getMyTournamentDetails => typeof(GetMyTournamentDetailsRequest),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandResponseType(OSDKTournamentsComponentCommand command) => command switch
    {
        OSDKTournamentsComponentCommand.getMyTournamentDetails => typeof(MyTournamentDetails),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandErrorResponseType(OSDKTournamentsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(OSDKTournamentsComponentNotification notification) => typeof(NullStruct);
}

// NHL Legacy's GetMyTournamentDetailsResponse (from the game's TDF tables).
[TdfStruct]
public struct MyTournamentDetails
{
    [TdfMember("ACTI")] public bool mActive;
    [TdfMember("ATTR")] public string mAttribute;
    [TdfMember("LEVL")] public uint mLevel;
    [TdfMember("TEAM")] public int mTeamId;
    [TdfMember("TNID")] public uint mTournamentId;
    [TdfMember("TREE")] public List<NullStruct> mTree;
}
