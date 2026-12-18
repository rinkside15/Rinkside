using Blaze3SDK;
using BlazeCommon;
using Tdf;
using static ZamboniCommonComponents.Bases.SportsCupsComponentBase;

namespace Zamboni3.Components.Blaze;

// The cups of HUT Online Seasons (the game's SportsCups component, 2069), which the
// seasons screens ask for beside the season: no cup runs, so a club is in none.
internal class SportsCupsComponent : BlazeServerComponent<SportsCupsComponentCommand,
    SportsCupsComponentNotification, Blaze3RpcError>
{
    public SportsCupsComponent() : base(ZamboniCommonComponents.Bases.SportsCupsComponentBase.Id,
        ZamboniCommonComponents.Bases.SportsCupsComponentBase.Name)
    {
    }

    [BlazeCommand((ushort)SportsCupsComponentCommand.getCupInfo)]
    public Task<CupInfo> GetCupInfoAsync(CupMemberRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new CupInfo
        {
            mSeasonId = (uint)SportsSeasonsComponent.SeasonId,
            mCupId = 0,
            mStatus = 0,
            mTournamentStatus = 0,
        });
    }

    [BlazeCommand((ushort)SportsCupsComponentCommand.resetCupStatus)]
    public Task<NullStruct> ResetCupStatusAsync(CupMemberRequest request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)SportsCupsComponentCommand.setActiveCupId)]
    public Task<NullStruct> SetActiveCupIdAsync(NullStruct request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    public override Type GetCommandRequestType(SportsCupsComponentCommand command) => command switch
    {
        SportsCupsComponentCommand.getCupInfo => typeof(CupMemberRequest),
        SportsCupsComponentCommand.resetCupStatus => typeof(CupMemberRequest),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandResponseType(SportsCupsComponentCommand command) => command switch
    {
        SportsCupsComponentCommand.getCupInfo => typeof(CupInfo),
        _ => typeof(NullStruct)
    };

    public override Type GetCommandErrorResponseType(SportsCupsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(SportsCupsComponentNotification notification) => typeof(NullStruct);
}

[TdfStruct]
public struct CupMemberRequest
{
    [TdfMember("MID")] public long mMemberId;
    [TdfMember("MTYP")] public int mMemberType;
}

[TdfStruct]
public struct CupInfo
{
    [TdfMember("CET")] public long mCupEndTime;
    [TdfMember("CID")] public uint mCupId;
    [TdfMember("CST")] public long mCupStartTime;
    [TdfMember("NCT")] public long mNextCupTime;
    [TdfMember("QDIV")] public uint mQualifyingDivision;
    [TdfMember("RES")] public uint mResult;
    [TdfMember("SID")] public uint mSeasonId;
    [TdfMember("STAT")] public int mStatus;
    [TdfMember("TELG")] public byte mTournamentEligible;
    [TdfMember("TID")] public int mTournamentId;
    [TdfMember("TSTA")] public int mTournamentStatus;
}
