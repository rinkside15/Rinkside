using System;
using System.Collections.Generic;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Authentication;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Blaze.Redirector;
using Blaze3SDK.Components;
using BlazeCommon;

// A stand-in game for test_slot_processes.ps1: asks a redirector for the core address, or signs
// in to a core server and tries what a draining or outdated server refuses. Prints one line per
// step ("<step> ok <detail>" or "<step> error <Blaze3RpcError>").
internal static class SlotClient
{
    private const string Protocol = "NHL16_1.00";

    // ProtoFireConnection.ConnectAsync resolves even a literal address with Dns.GetHostEntry, which
    // on some PCs answers 127.0.0.1 with the machine's own IPv6/LAN addresses: connect to it as given.
    private static async Task<ProtoFireConnection> Connect(string host, int port)
    {
        if (!System.Net.IPAddress.TryParse(host, out var ip)) return await ProtoFireConnection.ConnectAsync(host, port, false);
        var sock = new System.Net.Sockets.Socket(ip.AddressFamily, System.Net.Sockets.SocketType.Stream, System.Net.Sockets.ProtocolType.Tcp);
        try { await sock.ConnectAsync(new System.Net.IPEndPoint(ip, port)); }
        catch (System.Net.Sockets.SocketException) { sock.Dispose(); return null; }
        var connection = new ProtoFireConnection(sock);
        connection.SetStream(new System.Net.Sockets.NetworkStream(sock, true));
        return connection;
    }

    public static async Task<int> Main(string[] args)
    {
        var (host, port) = (args[1], int.Parse(args[2]));
        var connection = await Connect(host, port) ?? throw new Exception($"no connection to {host}:{port}");
        var client = Blaze3.CreateBlazeClientConnection(connection);
        if (args[0] == "redirect")
        {
            var info = await new RedirectorComponentBase.Client(client).GetServerInstanceAsync(new ServerInstanceRequest
            {
                mBlazeSDKBuildDate = "", mBlazeSDKVersion = "", mClientName = "", mClientSkuId = "", mClientVersion = "",
                mConnectionProfile = "", mDirtySDKVersion = "", mEnvironment = "", mName = "", mPlatform = ""
            });
            Console.WriteLine($"redirect ok {info.mAddress.IpAddress!.Value.mHostname}:{info.mAddress.IpAddress!.Value.mPort}");
            return 0;
        }

        // session <host> <port> <name> <xuid> <steps...>: create, search, join:<game id>, hold:<file>
        var (name, xuid) = (args[3], ulong.Parse(args[4]));
        await new AuthenticationComponentBase.Client(client).XboxLoginAsync(new XboxLoginRequest { mEmail = "", mGamerTag = name, mXuid = xuid });
        Console.WriteLine("login ok " + name);
        var games = new GameManagerBase.Client(client);
        foreach (var step in args[5..])
        {
            var (what, arg) = step.Contains(':') ? (step[..step.IndexOf(':')], step[(step.IndexOf(':') + 1)..]) : (step, "");
            try
            {
                switch (what)
                {
                    case "create":
                        var created = await games.CreateGameAsync(new CreateGameRequest
                        {
                            mEntryCriteriaMap = new SortedDictionary<string, string>(),
                            mGameAttribs = new SortedDictionary<string, string> { ["OSDK_gameMode"] = "3" },
                            mGameName = "", mGameProtocolVersionString = Protocol, mPersistedGameId = "",
                            mHostNetworkAddressList = new List<NetworkAddress>(),
                            mMeshAttribs = new SortedDictionary<string, string>(),
                            mMaxPlayerCapacity = 12, mJoiningSlotType = SlotType.SLOT_PUBLIC,
                            mNetworkTopology = GameNetworkTopology.CLIENT_SERVER_DEDICATED,
                            mSlotCapacities = new List<ushort> { 0, 12 }, mVoipNetwork = VoipTopology.VOIP_DISABLED
                        });
                        Console.WriteLine("create ok " + created.mGameId);
                        break;
                    case "search":
                        await games.StartMatchmakingAsync(new StartMatchmakingRequest
                        {
                            mCriteriaData = new MatchmakingCriteriaData
                            {
                                mGenericRulePrefsList = new List<GenericRulePrefs>
                                {
                                    new() { mRuleName = "OSDK_gameMode", mDesiredValues = new List<string> { "1" }, mMinFitThresholdName = "" }
                                }
                            },
                            mGameName = "", mGameProtocolVersionString = Protocol
                        });
                        Console.WriteLine("search ok");
                        break;
                    case "join":
                        var joined = await games.JoinGameAsync(new JoinGameRequest
                        {
                            mGameId = uint.Parse(arg), mGameProtocolVersionString = Protocol, mJoinMethod = JoinMethod.JOIN_BY_BROWSING,
                            mPlayerAttribs = new SortedDictionary<string, string>()
                        });
                        Console.WriteLine("join ok " + joined.mGameId);
                        break;
                    case "lookup":  // lookupUsers by blaze id, as GM Connected names its league members
                        var users = await new UserSessionsBase.Client(client).LookupUsersAsync(new LookupUsersRequest
                        {
                            mLookupType = LookupUsersRequest.LookupType.BLAZE_ID,
                            mUserIdentificationList = new List<UserIdentification> { new() { mBlazeId = long.Parse(arg), mName = "" } }
                        });
                        Console.WriteLine(users.mUserDataList.Count > 0
                            ? "lookup ok " + users.mUserDataList[0].mUserInfo.mName : "lookup none");
                        break;
                    case "hold":  // stays signed in (in its game) until the file appears
                        while (!File.Exists(arg)) Thread.Sleep(200);
                        Console.WriteLine("hold ok");
                        break;
                }
            }
            catch (BlazeRpcException e)
            {
                Console.WriteLine($"{what} error {(Blaze3RpcError)e.ErrorCode}");
            }
        }
        connection.Disconnect();
        return 0;
    }
}
