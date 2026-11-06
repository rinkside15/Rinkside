using Tdf;

namespace Zamboni3;

// An EASHL club game's (gameType5) per-player report: the report's CPRT is an
// OSDKClubPlayerReport whose CCPR holds the pro's stats (NHLClubReportBase::PlayerReport), the
// same stats as an Online Team Play game's (CustomPlayerReportOtpLeagueGame) plus SPTS. Without
// these types the server could not decode them and every club game's pro stats were lost. Ids and
// tags from the game's own TDF tables. (OSDKClubPlayerReport's other members, CPCP CPGM CPHP CPID
// CPMI CPPO, are skipped.)
[TdfStruct(0xF6CC8808)]
public struct OsdkClubPlayerReport
{
    [TdfMember("CCPR")] public object? mClubPlayerReport;
}

[TdfStruct(0x50C332A8)]
public struct CustomPlayerReportClubGame
{

        [TdfMember("CGP")]
        public int mCGP;
        
        [TdfMember("CQD")]
        public int mCQD;
        
        [TdfMember("DGP")]
        public int mDGP;
        
        [TdfMember("DQD")]
        public int mDQD;
        
        [TdfMember("FNAM")]
        public string mFNAM;
        
        [TdfMember("FRST")]
        public string mFRST;
        
        [TdfMember("GBSH")]
        public int mGBSH;
        
        [TdfMember("GBSV")]
        public int mGBSV;
        
        [TdfMember("GDSV")]
        public int mGDSV;
        
        [TdfMember("GGA")]
        public int mGGA;
        
        [TdfMember("GGP")]
        public int mGGP;
        
        [TdfMember("GLOS")]
        public int mGLOS;
        
        [TdfMember("GLQD")]
        public int mGLQD;
        
        [TdfMember("GMIN")]
        public int mGMIN;
        
        [TdfMember("GOT")]
        public int mGOT;
        
        [TdfMember("GOVR")]
        public int mGOVR;
        
        [TdfMember("GPNS")]
        public int mGPNS;
        
        [TdfMember("GPOS")]
        public int mGPOS;
        
        [TdfMember("GPSV")]
        public int mGPSV;
        
        [TdfMember("GSAV")]
        public int mGSAV;
        
        [TdfMember("GSHT")]
        public int mGSHT;
        
        [TdfMember("GSO")]
        public int mGSO;
        
        [TdfMember("GSOP")]
        public int mGSOP;
        
        [TdfMember("GSOS")]
        public int mGSOS;
        
        [TdfMember("GSOV")]
        public int mGSOV;
        
        [TdfMember("GSTA")]
        public int mGSTA;
        
        [TdfMember("GSVP")]
        public float mGSVP;
        
        [TdfMember("GTEM")]
        public int mGTEM;
        
        [TdfMember("GWIN")]
        public int mGWIN;
        
        [TdfMember("LAST")]
        public string mLAST;
        
        [TdfMember("LGP")]
        public int mLGP;
        
        [TdfMember("LKC")]
        public int mLKC;
        
        [TdfMember("LKGL")]
        public int mLKGL;
        
        [TdfMember("LKLD")]
        public int mLKLD;
        
        [TdfMember("LKLP")]
        public int mLKLP;
        
        [TdfMember("LKLW")]
        public int mLKLW;
        
        [TdfMember("LKRD")]
        public int mLKRD;
        
        [TdfMember("LKRW")]
        public int mLKRW;
        
        [TdfMember("LWQD")]
        public int mLWQD;
        
        [TdfMember("POST")]
        public int mPOST;
        
        [TdfMember("RGP")]
        public int mRGP;
        
        [TdfMember("RWQD")]
        public int mRWQD;
        
        [TdfMember("SASS")]
        public int mSASS;
        
        [TdfMember("SBS")]
        public int mSBS;
        
        [TdfMember("SDEK")]
        public int mSDEK;
        
        [TdfMember("SDKM")]
        public int mSDKM;
        
        [TdfMember("SFGT")]
        public int mSFGT;
        
        [TdfMember("SFOT")]
        public int mSFOT;
        
        [TdfMember("SFOW")]
        public int mSFOW;
        
        [TdfMember("SFTW")]
        public int mSFTW;
        
        [TdfMember("SGLS")]
        public int mSGLS;
        
        [TdfMember("SGVA")]
        public int mSGVA;
        
        [TdfMember("SGWG")]
        public int mSGWG;
        
        [TdfMember("SHIT")]
        public int mSHIT;
        
        [TdfMember("SKGP")]
        public int mSKGP;
        
        [TdfMember("SLOS")]
        public int mSLOS;
        
        [TdfMember("SOFF")]
        public int mSOFF;
        
        [TdfMember("SOVR")]
        public int mSOVR;
        
        [TdfMember("SPIM")]
        public int mSPIM;
        
        [TdfMember("SPLU")]
        public int mSPLU;
        
        [TdfMember("SPOS")]
        public int mSPOS;
        
        [TdfMember("SPPG")]
        public int mSPPG;
        
        [TdfMember("SPTS")]
        public int mSPTS;
        
        [TdfMember("SSCC")]
        public int mSSCC;
        
        [TdfMember("SSCG")]
        public int mSSCG;
        
        [TdfMember("SSHG")]
        public int mSSHG;
        
        [TdfMember("SSHT")]
        public int mSSHT;
        
        [TdfMember("SSTA")]
        public int mSSTA;
        
        [TdfMember("STAK")]
        public int mSTAK;
        
        [TdfMember("STEM")]
        public int mSTEM;
        
        [TdfMember("SWIN")]
        public int mSWIN;
}
