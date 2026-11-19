using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Util;
using Blaze3SDK.Components;
using BlazeCommon;

namespace Zamboni3.Components.Blaze;

internal class UtilComponent : UtilComponentBase.Server
{
    public override Task<PreAuthResponse> PreAuthAsync(PreAuthRequest request, BlazeRpcContext context)
    {
        var pingSitesConfig = Program.ZamboniConfig.GameServerProviders;
        var responsePingSites = new SortedDictionary<string, QosPingSiteInfo>();
        foreach (var configSection in pingSitesConfig)
        {
            responsePingSites.Add(configSection.Key, new QosPingSiteInfo
            {
                mAddress = configSection.Value.ResolveIp(),
                mPort = configSection.Value.PingSitePort,
                mSiteName = configSection.Key
            });
        }

        return Task.FromResult(new PreAuthResponse
        {
            mAuthenticationSource = "303107",
            mComponentIds = new List<ushort>
            {
                1, 4, 5, 7, 9, 10, 11, 12, 13, 15, 21, 25, 28, 2249, 2250, 2251, 2262, 2268, 30722
            },
            mConfig = new FetchConfigResponse
            {
                mConfig = new SortedDictionary<string, string>
                {
                    { "connIdleTimeout", "120s" },
                    { "defaultRequestTimeout", "80s" },
                    { "pingPeriod", "20s" },
                    { "voipHeadsetUpdateRate", "1000" },
                    { "xlspConnectionIdleTimeout", "300" }
                }
            },
            mEEFA = true,
            mESRC = "nhl-2016-xbl2",
            mINST = "nhl-2016-xbl2",
            mUnderageSupported = false,
            mPersonaNamespace = "cem_ea_id",
            mLegalDocGameIdentifier = "nhl-2016-xbl2",
            mPlatform = "xenon",
            mQosSettings = new QosConfigInfo
            {
                mBandwidthPingSiteInfo = new QosPingSiteInfo
                {
                    mAddress = Program.GameServerIp,
                    mPort = 17502,
                    mSiteName = "qos"
                },
                mNumLatencyProbes = 10,
                mPingSiteInfoByAliasMap = responsePingSites,
                mServiceId = 1161889797
            },
            mRegistrationSource = "303107",
            mServerVersion = Program.Name
        });
    }

    public override Task<PostAuthResponse> PostAuthAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new PostAuthResponse
        {
            // mPssConfig = new PssConfig
            // {
            //     mAddress = Program.GameServerIp,
            //     mInitialReportTypes = PssReportTypes.None,
            //     mNpCommSignature = new byte[]
            //     {
            //     },
            //     mOfferIds = new List<string>(),
            //     mPort = 7667,
            //     mProjectId = "",
            //     mTitleId = 0
            // },
            mTelemetryServer = GetTele(),
            mTickerServer = GetTicker(),
            mUserOptions = new UserOptions
            {
                mTelemetryOpt = TelemetryOpt.TELEMETRY_OPT_OUT,
                mUserId = 301116
            }
        });
    }

    public override Task<PingResponse> PingAsync(NullStruct request, BlazeRpcContext context)
    {
        var time = Util.TimeNow();
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID);
        if (serverPlayer != null) serverPlayer.LastPingedTime = time;
        return Task.FromResult(new PingResponse
        {
            mServerTime = time
        });
    }

    public override Task<GetTelemetryServerResponse> GetTelemetryServerAsync(GetTelemetryServerRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(GetTele());
    }

    public override async Task<UserSettingsLoadAllResponse> UserSettingsLoadAllAsync(UserSettingsLoadAllRequest request, BlazeRpcContext context)
    {
        if (!Program.Database.isEnabled) return new UserSettingsLoadAllResponse();
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)!;
        var settings = await Database.GetAllUserSettings(serverPlayer.UserIdentification.mAccountId);
        return new UserSettingsLoadAllResponse
        {
            mDataMap = settings
        };
    }

    public override async Task<UserSettingsResponse> UserSettingsLoadAsync(UserSettingsLoadRequest request, BlazeRpcContext context)
    {
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)!;
        var setting = Program.Database.isEnabled
            ? await Database.GetUserSetting(serverPlayer.UserIdentification.mAccountId, request.mKey)
            : "";
        // EA SPORTS Hockey League's pro level (skater, goalie), the highest the pro reached: it counts
        // down, 17 a new pro (the game's own value for a level it cannot read, sub_829435E8) to 0 the
        // top. The game levels a pro up from its stats and saves the lower number (sub_82943698
        // saves only a lower one); with no level the game skips its level checks, so a new pro gets 17.
        if (setting.Length == 0 && request.mKey is "skproglevel" or "glproglevel") setting = "17";
        // Test switch: every player gets this progression level (see documentation/workflows/testing-and-rigs.md).
        if (request.mKey is "skproglevel" or "glproglevel"
            && Environment.GetEnvironmentVariable("RINKSIDE_TEST_PROGLEVEL") is { Length: > 0 } testLevel)
            setting = testLevel;
        return new UserSettingsResponse
        {
            mData = setting,
            mKey = request.mKey
        };
    }

    public override async Task<NullStruct> UserSettingsSaveAsync(UserSettingsSaveRequest request, BlazeRpcContext context)
    {
        if (!Program.Database.isEnabled) return new NullStruct();
        if (request.mKey.Equals("FirstTimeFlag")) return new NullStruct();
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID)!;
        await Database.SetUserSetting(serverPlayer.UserIdentification.mAccountId, request.mKey, request.mData);
        return new NullStruct();
    }

    private GetTelemetryServerResponse GetTele()
    {
        return new GetTelemetryServerResponse
        {
            mAddress = Program.GameServerIp,
            mDisable = "disa",
            mFilter = "filt",
            mIsAnonymous = false,
            mKey = "key",
            mLocale = 1701729619,
            mNoToggleOk = "nook",
            mPort = 6767,
            mSendDelay = 10,
            mSendPercentage = 10,
            mSessionID = "id",
            mUseServerTime = "true"
        };
    }

    private GetTickerServerResponse GetTicker()
    {
        return new GetTickerServerResponse
        {
            mAddress = Program.GameServerIp,
            mKey = "key",
            mPort = 6776
        };
    }


    // EASHL's club regions (the keys ZamboniDevelopment found the game wants): no ping-site
    // regions; the club regions a club picks (the game shows these names). A config file's own values win.
    private const string Regions = "1=North America,2=Europe,3=Rest of World";

    private static readonly Dictionary<string, string> ClubsConfig = new()
    {
        ["OSDK_CLUBS_PING_SITE_BASED_REGIONS_ENABLED"] = "0",
        ["OSDK_CLUBS_PING_SITE_REGIONS_MAP"] = Regions,
        ["OSDK_CLUBS_REGIONS_ID_TAG_MAP"] = Regions,
        // A club plays with whoever is in its dressing room, even one player (EA wanted 2).
        ["OSDK_CLUBS_MIN_USERS_FOR_GAME"] = "1",
        ["OSDK_CLUBS_MIN_USERS_LEAGUE_0"] = "1",
        // Community > Lobby (RoomsComponent): Online Team Play's community play enters a room
        // of this category.
        ["OSDK_OTP_ROOM_CAT_ID"] = RoomsComponent.OtpCategory.ToString()
    };

    public override Task<FetchConfigResponse> FetchClientConfigAsync(FetchClientConfigRequest request, BlazeRpcContext context)
    {
        var config = new SortedDictionary<string, string>(Program.ZamboniConfig.Config);
        foreach (var (key, value) in ClubsConfig) config.TryAdd(key, value);
        return Task.FromResult(new FetchConfigResponse { mConfig = config });
    }

    // Text the game asks the server for. The login's "Welcome back" screen (welcomebackscreen)
    // shows nothing for a string the server sends back as its own id: it welcomes to RinkSide.
    private const string WelcomeText =
        "Welcome to RinkSide! Play Online Versus (ranked), Team Play, EASHL with your club and Hockey " +
        "Ultimate Team with this season's players. Rosters and pictures update by themselves. " +
        "Join us on Discord: zamboni.gg/discord";

    private static readonly Dictionary<string, string> ServerStrings = new()
    {
        ["SDB_EA_ACCT_WELCOME_BACK_HEADER"] = "Welcome to RinkSide",
        ["SDB_ORIGIN_ACCT_WELCOME_BACK_BODY"] = WelcomeText,
        ["SDB_EA_ACCT_WELCOME_BACK_BODY_CUSTOM"] = WelcomeText,
        ["SDB_EA_ACCT_WELCOME_BACK_SEASONTICKET_BODY"] = WelcomeText,
        ["SDB_EA_ACCT_WELCOME_BACK_SEASONTICKET_BODY_CUSTOM"] = WelcomeText,
        ["SDB_CONTINUE"] = "Continue",
        ["SDB_BACK"] = "Back",
    };

    public override Task<LocalizeStringsResponse> LocalizeStringsAsync(LocalizeStringsRequest request, BlazeRpcContext context)
    {
        var retList = new SortedDictionary<string, string>();
        // A request can name no strings (no LSID): nothing to localize.
        foreach (var variable in request.mStringIds ?? new List<string>())
        {
            retList.TryAdd(variable, ServerStrings.GetValueOrDefault(variable, variable));
        }

        return Task.FromResult(new LocalizeStringsResponse
        {
            mLocalizedStrings = retList
        });
    }

    public override Task<FilterUserTextResponse> FilterForProfanityAsync(FilterUserTextResponse request, BlazeRpcContext context)
    {
        var response = new List<FilteredUserText>();

        foreach (var filteredUserText in request.mFilteredTextList)
            response.Add(new FilteredUserText
            {
                mFilteredText = filteredUserText.mFilteredText,
                mResult = FilterResult.FILTER_RESULT_PASSED
            });

        return Task.FromResult(new FilterUserTextResponse
        {
            mFilteredTextList = response
        });
    }

    public override Task<NullStruct> SetClientMetricsAsync(ClientMetrics request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }
}