using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Authentication;
using Blaze3SDK.Blaze.GameManager;
using Blaze3SDK.Blaze.Util;
using Blaze3SDK.Components;
using BlazeCommon;
using ZamboniUltimateTeam;
using ZamboniUltimateTeam.Requests;
using ZamboniUltimateTeam.Responses;

// A stand-in game for test_blaze_protocol.ps1: sends Blaze commands in the order given, signed in
// or not, and prints one line per step: "<step> ok <detail>", "<step> error <Blaze3RpcError>" (the
// server answered with an error) or "<step> fail <exception>" (no answer: the server threw, the
// connection dropped or the step timed out). The rig decides which answer each step must get.
//
// test_blaze_protocol_client <host> <port> <steps...>; a step's answer is labelled with its name
// before any ':' ("login ok rig_a" for login:rig_a:1).
// Steps: login:<name>:<xuid>  logout  settings-load  settings-loadall  settings-save
//        create  search  join:<game id>  deckinfo
//        viewcards-absent  viewcards-empty  viewcards-id:<card id>  viewcards-missing
//        drop (closes the socket without signing out; later steps fail)
//        race:<step> (sends the step and closes the socket without waiting for the answer)
internal static class ProtocolClient
{
    private const string Protocol = "NHL16_1.00";
    private static readonly TimeSpan StepTimeout = TimeSpan.FromSeconds(8);

    private static async Task<ProtoFireConnection> Connect(string host, int port)
    {
        if (!System.Net.IPAddress.TryParse(host, out var ip)) return await ProtoFireConnection.ConnectAsync(host, port, false);
        var sock = new System.Net.Sockets.Socket(ip.AddressFamily, System.Net.Sockets.SocketType.Stream, System.Net.Sockets.ProtocolType.Tcp);
        await sock.ConnectAsync(new System.Net.IPEndPoint(ip, port));
        var connection = new ProtoFireConnection(sock);
        connection.SetStream(new System.Net.Sockets.NetworkStream(sock, true));
        return connection;
    }

    public static async Task<int> Main(string[] args)
    {
        var (host, port) = (args[0], int.Parse(args[1]));
        var connection = await Connect(host, port);
        var client = Blaze3.CreateBlazeClientConnection(connection);
        var util = new UtilComponentBase.Client(client);
        var auth = new AuthenticationComponentBase.Client(client);
        var games = new GameManagerBase.Client(client);
        var hut = new CardHouseComponentBase.Client(client);
        ulong xuid = 0;

        async Task<string> Run(string what, string arg)
        {
            switch (what)
            {
                case "login":
                    var parts = arg.Split(':');
                    xuid = ulong.Parse(parts[1]);
                    await auth.XboxLoginAsync(new XboxLoginRequest { mEmail = "", mGamerTag = parts[0], mXuid = xuid });
                    return parts[0];
                case "logout":
                    await auth.LogoutAsync();
                    return "";
                case "settings-load":
                    var one = await util.UserSettingsLoadAsync(new UserSettingsLoadRequest { mKey = "rig", mUserId = 0 });
                    return "data=" + (one.mData ?? "");
                case "settings-loadall":
                    var all = await util.UserSettingsLoadAllAsync(new UserSettingsLoadAllRequest { mUserId = 0 });
                    return "keys=" + (all.mDataMap?.Count ?? 0);
                case "settings-save":
                    await util.UserSettingsSaveAsync(new UserSettingsSaveRequest { mKey = "rig", mData = "saved", mUserId = 0 });
                    return "";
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
                    return created.mGameId.ToString();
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
                    return "";
                case "join":
                    var joined = await games.JoinGameAsync(new JoinGameRequest
                    {
                        mGameId = uint.Parse(arg), mGameProtocolVersionString = Protocol, mJoinMethod = JoinMethod.JOIN_BY_BROWSING,
                        mPlayerAttribs = new SortedDictionary<string, string>()
                    });
                    return joined.mGameId.ToString();
                case "deckinfo":
                    var deck = await hut.GetDeckInfoAsync(new DeckInfoRequest { mPersona = "", mUserId = xuid });
                    return "unassigned=" + (deck.mUnassignedCardDataList?.Count ?? 0);
                case "viewcards-absent":
                    return Cards(await hut.ViewCardsAsync(new ViewCardsRequest { mCardIdList = null, mUserId = xuid }));
                case "viewcards-empty":
                    return Cards(await hut.ViewCardsAsync(new ViewCardsRequest { mCardIdList = new List<long>(), mUserId = xuid }));
                case "viewcards-id":
                    var id = long.Parse(arg);
                    return Cards(await hut.ViewCardsAsync(new ViewCardsRequest { mCardIdList = new List<long> { id }, mUserId = xuid }));
                case "viewcards-missing":
                    return Cards(await hut.ViewCardsAsync(new ViewCardsRequest { mCardIdList = new List<long> { long.MaxValue - 7 }, mUserId = xuid }));
                default:
                    throw new ArgumentException("unknown step " + what);
            }
        }

        static string Cards(ViewCardsResponse r) =>
            "cards=" + (r.mCardDataList?.Count ?? 0) + " ids=" + string.Join(",", (r.mCardDataList ?? new()).Select(c => c.mCardId));

        foreach (var step in args[2..])
        {
            if (step == "drop") { connection.Disconnect(); Console.WriteLine("drop ok"); continue; }
            var race = step.StartsWith("race:");
            var body = race ? step[5..] : step;
            var (what, arg) = body.Contains(':') ? (body[..body.IndexOf(':')], body[(body.IndexOf(':') + 1)..]) : (body, "");
            var task = Run(what, arg);
            var label = race ? "race:" + what : what;
            if (race)
            {
                connection.Disconnect();
                Console.WriteLine(label + " ok sent");
                continue;
            }
            try
            {
                if (await Task.WhenAny(task, Task.Delay(StepTimeout)) != task) { Console.WriteLine(label + " fail timeout"); continue; }
                Console.WriteLine(label + " ok " + await task);
            }
            catch (BlazeRpcException e) { Console.WriteLine(label + " error " + (Blaze3RpcError)e.ErrorCode); }
            catch (Exception e) { Console.WriteLine(label + " fail " + e.GetType().Name + ": " + e.Message.Split('\n')[0]); }
        }
        return 0;
    }
}
