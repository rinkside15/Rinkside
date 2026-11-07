using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Authentication;
using Blaze3SDK.Blaze.Util;
using Blaze3SDK.Components;
using BlazeCommon;
using Tdf;

namespace Zamboni3.Components.Blaze;

internal class AuthenticationComponent : AuthenticationComponentBase.Server
{
    private static readonly NLog.Logger Logger = NLog.LogManager.GetCurrentClassLogger();

    // Xbox 360 (NHL Legacy recomp): xboxLogin carries the XUID and gamertag the
    // recomp's emulated Live hands out. With RequireVerifiedPlayers the match server
    // vouches for them (the launcher's game ticket in the game tunnel).
    public override async Task<ConsoleLoginResponse> XboxLoginAsync(XboxLoginRequest request, BlazeRpcContext context)
    {
        var id = (long)(request.mXuid & 0x7FFFFFFFFFFFFFFF);
        var name = string.IsNullOrEmpty(request.mGamerTag) ? "Player" + (id & 0xFFFF) : request.mGamerTag;
        var config = Program.ZamboniConfig;
        // An observer (Observers.cs) signs in once under the name it was minted, unverified.
        ObserverTicket? observer = null;
        if (!string.IsNullOrEmpty(config.ObserverKey) && BlazePolicy.IsReservedName(name))
        {
            // Same account id as a player's session: that player would lose it (AddServerPlayer).
            if (ServerManager.GetServerPlayerByUserId(id) is { Observer: null })
            {
                Logger.Warn("observer sign-in refused: its account id is a player's");
                throw new BlazeRpcException(Blaze3RpcError.AUTH_ERR_INVALID_PERSONA);
            }
            // Only from the address that said the relay hello with this name's token (the
            // pending-name gap): a name alone is no credential. The copy says its hello at start;
            // give it up to 10 s in case it signs in first.
            var from = (context.Connection.Socket.RemoteEndPoint as System.Net.IPEndPoint)?.Address ?? System.Net.IPAddress.None;
            await Observers.WaitHello(name, from, TimeSpan.FromSeconds(10));
            observer = Observers.TryLogin(name, DateTimeOffset.UtcNow, from);
            if (observer == null) Logger.Warn($"observer sign-in as {name} refused: no pending ticket with a relay hello from that address");
        }
        if (observer == null && config.RequireVerifiedPlayers && !string.IsNullOrEmpty(config.MatchServerUrl))
        {
            var ip = (context.Connection.Socket.RemoteEndPoint as System.Net.IPEndPoint)?.Address.MapToIPv4().ToString() ?? "";
            var verified = await ResultForwarder.VerifiedName(request.mXuid, ip);
            if (verified == null)
            {
                Logger.Warn($"{name}: sign-in refused (no verified game for {request.mXuid:X16} from {ip})");
                throw new BlazeRpcException(Blaze3RpcError.AUTH_ERR_INVALID_TOKEN);
            }
            name = verified;
        }
        if (observer == null && config.RejectReservedNames && BlazePolicy.IsReservedName(name))
        {
            Logger.Warn("sign-in refused: the name starts with '@', which is kept for observers");
            throw new BlazeRpcException(Blaze3RpcError.AUTH_ERR_INVALID_PERSONA);
        }

        var userIdentification = new UserIdentification
        {
            mAccountId = id,
            mAccountLocale = 1701729619,
            mBlazeId = id,
            mExternalId = request.mXuid,
            mName = name,
            mORIG = request.mXuid
        };

        var sessionInfo = new SessionInfo
        {
            mBlazeUserId = id,
            mIsFirstLogin = false,
            mSessionKey = "nhl-legacy-recomp-" + id.ToString("x"),
            mLastLoginDateTime = 10,
            mEmail = request.mEmail ?? "",
            mPersonaDetails = new PersonaDetails
            {
                mDisplayName = name,
                mLastAuthenticated = 0,
                mPersonaId = id,
                mPlatform = ExternalSystemId.XBOX,
                mStatus = PersonaStatus.ACTIVE,
                mExtId = request.mXuid,
                mExternalSystemId = ExternalSystemId.XBOX
            },
            mUserId = id
        };

        var signedIn = new ServerPlayer(context.BlazeConnection, userIdentification, sessionInfo) { Observer = observer };
        if (observer != null) Observers.Sessions[context.Connection.ID] = signedIn;
        UserSessionsComponent.Remember(userIdentification);
        Logger.Info($"{name}: logged in from {context.Connection.Socket.RemoteEndPoint}");
        Clubs.Renamed(id, name);

        return new ConsoleLoginResponse
        {
            mCanAgeUp = false,
            mANON = false,
            mNeedsLegalDoc = false,
            mSessionInfo = sessionInfo,
            mIsOfLegalContactAge = true,
            mIsUnderAge = false
        };
    }


    public override Task<AccountInfo> GetAccountAsync(NullStruct request, BlazeRpcContext context)
    {
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID);

        return Task.FromResult(new AccountInfo
        {
            mAnonymousUser = false,
            mAuthenticationSource = "303107",
            mCountry = "idc",
            mDOB = "dob",
            mDateCreated = "67.67.67",
            mEmail = "maili",
            mEmailStatus = EmailStatus.VERIFIED,
            mGlobalOptin = 1,
            mLanguage = "language",
            mLastAuth = "10",
            mParentalEmail = "parentrs",
            mReasonCode = StatusReason.NONE,
            mStatus = AccountStatus.ACTIVE,
            mThirdPartyOptin = 1,
            mTosVersion = "tosverison",
            mUnderageUser = false,
            mUserId = serverPlayer.UserIdentification.mAccountId
        });
    }

    public override Task<NullStruct> HasEntitlementAsync(HasEntitlementRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }
    
    public override Task<NullStruct> LogoutAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }
    
    public override Task<GetTosInfoResponse> GetTosInfoAsync(GetTosInfoRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new GetTosInfoResponse
        {
            mEaMayContact = 0,
            mPartnersMayContact = 0,
            mPrivacyPolicyUri = "",
            mTosHost = "",
            mTosUri = ""
        });
    }

    public override Task<Entitlements> ListUserEntitlements2Async(ListUserEntitlements2Request request, BlazeRpcContext context)
    {
        return Task.FromResult(new Entitlements
        {
            mEntitlements = new List<Entitlement>()
        });
    }
}