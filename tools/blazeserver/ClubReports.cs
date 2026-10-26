using Tdf;

namespace Zamboni3;

// An EASHL club game's report (gameType5): the game report's CGRT holds an OSDKClubReport, one
// OSDKClubClubReport per club with its score and result. Ids and tags from the game's own TDF
// tables (Blaze::GameReporting::OSDKClubGameReportBase).
[TdfStruct(0x15011807)]
public struct OsdkClubReport
{
    [TdfMember("CDRN")] public SortedDictionary<ulong, OsdkClubClubReport> mClubReports;
}

[TdfStruct(0xDD2426DD)]
public struct OsdkClubClubReport
{
    [TdfMember("CCID")] public long mClubId;
    [TdfMember("CHOM")] public long mHome;
    [TdfMember("CLOS")] public long mLosses;
    [TdfMember("COTL")] public long mOvertimeLosses;
    [TdfMember("CRLT")] public long mResult;
    [TdfMember("CSCR")] public long mScore;
    [TdfMember("CTEM")] public long mTeam;
    [TdfMember("CTIE")] public long mTies;
    [TdfMember("CWIN")] public long mWins;
}
