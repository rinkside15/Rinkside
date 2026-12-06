using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Rooms;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;
using static Blaze3SDK.Components.RoomsComponentBase;

namespace Zamboni3.Components.Blaze;

// Rooms (component 21): the game's own lobby (EA's OSDK lobby: main menu Lobby before
// RinkSide, now EASHL > Lobby). A view is one
// of the room list's filters, a category a kind of room in it, a room a place players gather:
// the room screen shows who is in it, its chat (MessagingComponent, to the room) and the
// games made from it (GameManager's game browser: games whose OSDK_roomId is the room), and
// a game is made and joined through the usual GameManager calls. Nothing here is stored; a
// player who signs off leaves their room, and a room a player made goes when it empties.
//
// Its own server component for the reason PlaygroupsComponent is: the SDK gives these
// commands no types. The structs are the SDK's (the client's TDF tables, guest 0x823280F0
// on, have the same members).
internal class RoomsComponent : BlazeServerComponent<RoomsComponentCommand, RoomsComponentNotification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public RoomsComponent() : base(RoomsComponentBase.Id, RoomsComponentBase.Name)
    {
    }

    private static readonly Dictionary<RoomsComponentCommand, System.Reflection.MethodInfo> Commands =
        typeof(RoomsComponent).GetMethods()
            .Select(m => (m, a: m.GetCustomAttributes(typeof(BlazeCommand), false).OfType<BlazeCommand>().FirstOrDefault()))
            .Where(x => x.a != null).ToDictionary(x => (RoomsComponentCommand)x.a!.Id, x => x.m);

    public override Type GetCommandRequestType(RoomsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.GetParameters()[0].ParameterType : typeof(NullStruct);

    public override Type GetCommandResponseType(RoomsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.ReturnType.GetGenericArguments()[0] : typeof(NullStruct);

    public override Type GetCommandErrorResponseType(RoomsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(RoomsComponentNotification notification) =>
        RoomsComponentBase.GetNotificationType(notification);

    // ---- the lobby's layout ----

    public const uint ViewId = 1;
    // The view's room categories. The Online Team Play category's id is the client config's
    // OSDK_OTP_ROOM_CAT_ID (UtilComponent), where OTP's community play finds its room.
    public const uint VersusCategory = 1, OtpCategory = 2, UserCategory = 3;
    private const int RoomCapacity = 100, UserRoomCapacity = 24, MaxUserRooms = 50, MaxRoomAttributes = 64;

    private class Room
    {
        public RoomData Data;
        public readonly List<(ServerPlayer Player, RoomMemberData Member)> Members = new();
        public IEnumerable<ServerPlayer> Players => Members.Select(m => m.Player);
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<uint, RoomCategoryData> Categories = new();
    private static readonly Dictionary<uint, Room> Rooms = new();
    // Who watches the view (the room list) and so hears of rooms coming and going.
    private static readonly HashSet<long> ViewWatchers = new();
    private static uint _nextRoomId = 1;

    // One permanent room, the Team Play Lobby, where Team Play / EASHL drop-in sessions are made
    // and joined (Online Versus has its own matchmaking: Ranked Quick Match, Play a Friend).
    // Player rooms (Create Room, with a password if the maker gives one) are Team Play rooms too.
    // VersusCategory is kept for its id; it has no rooms.
    static RoomsComponent()
    {
        AddCategory(OtpCategory, "Online Team Play", "Team up: up to six a side.",
            RoomMeta("3"));
        AddCategory(UserCategory, "Player Rooms", "Rooms players made.", RoomMeta("3"), userCreated: true);
        AddRoom(OtpCategory, "Team Play Lobby", RoomCapacity, attributes: RoomMeta("3"));
    }

    // A room's (and its category's) OSDK metadata. The game reads a boolean as true when it
    // starts with T or Y (sub_82EABA58), so "true"/"false". OSDK.games: the room screen offers
    // Create Match / View Sessions. OSDK.mode: the game mode its games are (1 Online Versus
    // Play, 3 Online Team Play). OSDK.type: ranked or not.
    private static SortedDictionary<string, string> RoomMeta(string mode) => new()
    {
        ["OSDK.mode"] = mode,
        ["OSDK.type"] = "1",
        ["OSDK.games"] = "true",
        ["OSDK.allowRoomInvites"] = "true"
    };

    // The lobby's pictures: how it works (tools/content/lobby_picture.py). The room list's view tile
    // shows the view's OSDK.image0 under its name, a room's screen the room's OSDK.image0 (a
    // room list row would show its category's as a thumbnail: categories have none). The game
    // loads them over plain HTTP (ProtoHttp; .png/.gif/.jpg) from an address of at most 31
    // characters (it cuts a longer one): the match server's web/<name> on its own port at this
    // machine's public address (CoreServerIp). None without a match server.
    private static string PictureUrl(string name)
    {
        if (!Uri.TryCreate(Program.ZamboniConfig.MatchServerUrl, UriKind.Absolute, out var match) ||
            match.Scheme != "http" || string.IsNullOrEmpty(Program.GameServerIp)) return "";
        var url = $"http://{Program.GameServerIp}:{match.Port}/{name}";
        return url.Length <= 31 ? url : "";
    }

    private static RoomViewData View() => new()
    {
        mViewId = ViewId,
        mName = "RinkSide",
        mDisplayName = "RinkSide",
        // The game lists a view only if every one of its room module's checks passes
        // (sub_82E870C0). One looks the view's OSDK.sponsoredeventid up among the sponsored
        // events (sub_82F264D0) and hides the view when there is no such event: so no
        // sponsored event id at all (the client reads it as -1, none).
        mClientMetaData = new SortedDictionary<string, string>
        {
            ["OSDK.defaultView"] = "true",
            ["OSDK.createrooms"] = "true",
            ["OSDK.createmaxpop"] = UserRoomCapacity.ToString(),
            ["OSDK.lounge"] = "false",
            // The tile's picture: how the lobby works (tools/content/lobby_picture.py).
            ["OSDK.image0"] = PictureUrl("l.png")
        },
        mGameMetaData = new SortedDictionary<string, string>(),
        mMaxUserRooms = MaxUserRooms,
        mNumUserRooms = (uint)Rooms.Values.Count(r => r.Data.mIsUserCreated)
    };

    private static void AddCategory(uint id, string name, string description, SortedDictionary<string, string> meta,
                                    bool userCreated = false)
    {
        Categories[id] = new RoomCategoryData
        {
            mCategoryId = id,
            mViewId = ViewId,
            mName = name,
            mDisplayName = name,
            mRoomDisplayName = name,
            mDescription = description,
            mCapacity = (uint)(userCreated ? UserRoomCapacity : RoomCapacity),
            mClientMetaData = meta,
            mGameMetaData = new SortedDictionary<string, string>(),
            mEntryCriteria = new SortedDictionary<string, string>(),
            mFlags = RoomCategoryFlags.None,
            mIsUserCreated = userCreated,
            mLocale = "",
            mPassword = ""
        };
    }

    private static Room AddRoom(uint category, string name, int capacity, ServerPlayer? creator = null,
                                string password = "", SortedDictionary<string, string>? attributes = null)
    {
        var id = _nextRoomId++;
        var room = new Room
        {
            Data = new RoomData
            {
                mRoomId = id,
                mCategoryId = category,
                mName = name,
                mCapacity = capacity,
                mAttributes = attributes ?? new SortedDictionary<string, string>(),
                mEntryCriteria = new SortedDictionary<string, string>(),
                mBannedUsers = new List<long>(),
                mCreationTime = (uint)DateTimeOffset.UtcNow.ToUnixTimeSeconds(),
                mCreatorPersonaName = creator?.UserIdentification.mName ?? "RinkSide",
                mCreatorUserId = creator?.UserIdentification.mBlazeId ?? 0,
                mHostPersonaName = creator?.UserIdentification.mName ?? "",
                mHostUserId = creator?.UserIdentification.mBlazeId ?? 0,
                mIsUserCreated = creator != null,
                mAutoRemove = creator != null,
                mPassword = password,
                mPseudoValue = "",
                mRoomNumber = id,
                mPopulation = 0
            }
        };
        Rooms[id] = room;
        return room;
    }

    // The rooms and who is in them, sent to the match server with the players' statuses
    // (Presence) for the website's Lobbies. A player room with a password says so; its
    // password stays here.
    public static List<object> Snapshot()
    {
        lock (Lock)
            return Rooms.Values.OrderBy(r => r.Data.mCategoryId).ThenBy(r => r.Data.mRoomId).Select(r => (object)new
            {
                name = r.Data.mName,
                kind = r.Data.mCategoryId == OtpCategory ? "team_play" : "player",
                locked = !string.IsNullOrEmpty(r.Data.mPassword),
                capacity = r.Data.mCapacity,
                host = r.Data.mHostPersonaName,
                members = r.Members.Where(m => m.Player.Observer == null).Select(m => m.Player.UserIdentification.mName)
                                   .Where(n => !string.IsNullOrEmpty(n)).ToList()
            }).ToList();
    }

    // ---- helpers ----

    private static BlazeRpcException Error(Blaze3RpcError error) => new(error);

    private static ServerPlayer Me(BlazeRpcContext context) =>
        ServerManager.GetServerPlayerByConnectionId(context.Connection.ID) ?? throw Error(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);

    private static long Id(ServerPlayer p) => p.UserIdentification.mBlazeId;

    private static Task Notify(ServerPlayer to, RoomsComponentNotification what, object payload) =>
        to.BlazeServerConnection.NotifyAsync(RoomsComponentBase.Id, (ushort)what, payload, false);

    // Notifications that follow a command go out after its answer, as the game expects.
    private static void Later(IEnumerable<ServerPlayer> to, RoomsComponentNotification what, object payload)
    {
        var list = to.ToList();
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            foreach (var p in list)
                try { await Notify(p, what, payload); }
                catch (Exception e) { Logger.Warn($"rooms: {what} to {p.UserIdentification.mName}: {e.Message}"); }
        });
    }

    // Several notifications to one player, in order, after the command's answer.
    private static void LaterInOrder(ServerPlayer to, List<(RoomsComponentNotification What, object Payload)> list)
    {
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            foreach (var (what, payload) in list)
                try { await Notify(to, what, payload); }
                catch (Exception e) { Logger.Warn($"rooms: {what} to {to.UserIdentification.mName}: {e.Message}"); }
        });
    }

    // Tells `to` about the user `who` (UserAdded and their session data), then that they are in
    // the room.
    private static void MemberJoinedLater(ServerPlayer to, ServerPlayer who, RoomMemberData member)
    {
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            try
            {
                await UserSessionsBase.Server.NotifyUserAddedAsync(to.BlazeServerConnection,
                    new NotifyUserAdded { mUserInfo = who.UserIdentification });
                await UserSessionsBase.Server.NotifyUserSessionExtendedDataUpdateAsync(to.BlazeServerConnection,
                    new UserSessionExtendedDataUpdate { mExtendedData = who.ExtendedData, mUserId = Id(who) });
                await Notify(to, RoomsComponentNotification.RoomMemberJoined, member);
            }
            catch (Exception e) { Logger.Warn($"rooms: member {who.UserIdentification.mName} to {to.UserIdentification.mName}: {e.Message}"); }
        });
    }

    private static IEnumerable<ServerPlayer> Watchers() =>
        ServerManager.GetServerPlayers().Values.Where(p => ViewWatchers.Contains(Id(p)));

    // Who a member list shows whom: nobody sees an observer (an '@' session) but itself, and an
    // observer sees only the players of its ticket's game (C4: the first member is its game's).
    private static bool Sees(ServerPlayer viewer, ServerPlayer member) =>
        Id(viewer) == Id(member) ||
        member.Observer == null &&
        (viewer.Observer is not { } ticket ||
         ServerManager.GetServerGame(ticket.GameId)?.ServerPlayers.ContainsKey(member.UserIdentification.mAccountId) == true);

    // A room's members as players see them (no observers).
    private static IEnumerable<(ServerPlayer Player, RoomMemberData Member)> SeenMembers(Room room) =>
        room.Members.Where(m => m.Player.Observer == null);

    private static Room? RoomOf(ServerPlayer player) =>
        Rooms.Values.FirstOrDefault(r => r.Members.Any(m => Id(m.Player) == Id(player)));

    private static RoomMemberData MemberData(Room room, ServerPlayer player) => new()
    {
        mBlazeId = Id(player),
        mRoomId = room.Data.mRoomId,
        mMemberAttributes = new SortedDictionary<string, string>()
    };

    // The room as everyone sees it now. In the room list (listed) its population is Population;
    // a room's own data (lookupRoomData, joinRoom) gives its members: the game won't enter a
    // room whose population is more than its members (the Team Play Lobby while its players
    // are in a game: "The room you attempted to enter is no longer available").
    private static RoomData Snapshot(Room room, bool listed = false)
    {
        var data = room.Data;
        data.mPopulation = listed ? Population(room) : (uint)SeenMembers(room).Count();
        data.mAttributes = new SortedDictionary<string, string>(room.Data.mAttributes) { ["OSDK.image0"] = PictureUrl("r.png") };
        return data;
    }

    // Who a room counts: its members; the Team Play Lobby also counts everyone in Team Play now
    // (searching for, waiting in or playing a Team Play / EASHL drop-in game: mode 3), so the
    // room list shows how many are playing it, not only who has the room open.
    private static uint Population(Room room)
    {
        if (room.Data.mCategoryId != OtpCategory) return (uint)SeenMembers(room).Count();
        var ids = SeenMembers(room).Select(m => Id(m.Player)).ToHashSet();
        foreach (var queued in ServerManager.GetQueuedPlayers().Values)
            if (ServerManager.IsConnected(queued.ServerPlayer) && SearchMode(queued) == "3")
            {
                ids.Add(Id(queued.ServerPlayer));
                foreach (var companion in queued.Companions) ids.Add(Id(companion));
            }
        foreach (var game in ServerManager.GetServerGames().Values)
            if (game.ReplicatedGameData.mGameAttribs?.GetValueOrDefault("OSDK_gameMode") == "3")
                foreach (var player in game.ReplicatedGamePlayers.Values)
                    if (!string.IsNullOrEmpty(player.mPlayerName)) ids.Add(player.mPlayerId);
        return (uint)ids.Count;
    }

    private static string SearchMode(QueuedPlayer queued)
    {
        var rules = queued.StartMatchmakingRequest.mCriteriaData.mGenericRulePrefsList ?? new();
        var mode = rules.Find(r => r.mRuleName == "OSDK_gameMode");
        return mode.mDesiredValues is { Count: > 0 } values ? values[0] : "";
    }

    private static readonly Dictionary<uint, uint> SentPopulation = new();

    private static void SendPopulation()
    {
        var now = Rooms.Values.ToDictionary(r => r.Data.mRoomId, Population);
        SentPopulation.Clear();
        foreach (var (id, count) in now) SentPopulation[id] = count;
        var update = new RoomsPopulationUpdate
        {
            mPopulation = new SortedDictionary<uint, uint>(now),
            mPopulationAttributes = new SortedDictionary<uint, RoomsPopulationUpdate.RoomAttributes>()
        };
        Later(Watchers().Concat(Rooms.Values.SelectMany(r => r.Players)).DistinctBy(Id),
            RoomsComponentNotification.RoomPopulationUpdated, update);
    }

    private static void PopulationChanged()
    {
        SendPopulation();
        // A room's game list is its members' games (GameManager.SubscribeUserSet). Outside
        // this lock: the game lists take their own, then ask PlayersOf.
        _ = Task.Run(GameManager.UpdateGameLobbies);
    }

    // Called every few seconds (Presence): the room list hears of populations that changed
    // without anyone joining or leaving a room (players searching, games starting and ending).
    public static void RefreshPopulation()
    {
        lock (Lock)
        {
            if (Rooms.Values.All(r => SentPopulation.GetValueOrDefault(r.Data.mRoomId, uint.MaxValue) == Population(r))) return;
            SendPopulation();
        }
    }

    // Takes the player out of the room; a host who goes hands the room to the longest member,
    // and a player-made room that empties goes away.
    private static void Leave(Room room, ServerPlayer player, bool kicked = false)
    {
        var at = room.Members.FindIndex(m => Id(m.Player) == Id(player));
        if (at < 0) return;
        room.Members.RemoveAt(at);
        var id = room.Data.mRoomId;
        Logger.Info($"room {id} \"{room.Data.mName}\": {player.UserIdentification.mName} {(kicked ? "kicked" : "left")} ({room.Members.Count})");
        var removed = new RoomMemberRemoved { mRoomId = id, mUserId = Id(player) };
        Later(room.Players.Append(player).Where(p => Sees(p, player)), RoomsComponentNotification.RoomMemberLeft, removed);

        if (room.Data.mIsUserCreated && room.Members.Count == 0)
        {
            Rooms.Remove(id);
            Logger.Info($"room {id} \"{room.Data.mName}\" closed (empty)");
            Later(Watchers(), RoomsComponentNotification.RoomRemovedNotification, new RoomRemoved { mRoomId = id });
        }
        else if (room.Data.mHostUserId == Id(player) && room.Members.Count > 0)
        {
            // A player, if any: an observer's name would show as the host.
            var host = room.Members.Select(m => m.Player).FirstOrDefault(p => p.Observer == null) ?? room.Members[0].Player;
            room.Data.mHostUserId = Id(host);
            room.Data.mHostPersonaName = host.UserIdentification.mName;
            Logger.Info($"room {id}: {host.UserIdentification.mName} is the host now");
            Later(room.Players, RoomsComponentNotification.RoomHostTransfer,
                new RoomHostTransfered { mRoomId = id, mUserId = Id(host) });
        }
        PopulationChanged();
    }

    // A player in a room is in no other: joining one leaves the last.
    private static (JoinRoomResponse, List<ServerPlayer> others) Join(Room room, ServerPlayer me)
    {
        var already = room.Members.Any(m => Id(m.Player) == Id(me));
        // A full room turns the player away before they leave the room they are in.
        if (!already && room.Members.Count >= room.Data.mCapacity) throw Error(Blaze3RpcError.ROOMS_ERR_ROOM_FULL);
        if (RoomOf(me) is { } current && current != room) Leave(current, me);
        var others = room.Players.Where(p => Id(p) != Id(me)).ToList();
        if (!already)
        {
            room.Members.Add((me, MemberData(room, me)));
            Logger.Info($"room {room.Data.mRoomId} \"{room.Data.mName}\": {me.UserIdentification.mName} joined ({room.Members.Count})");
        }
        // The joiner hears of everyone already there; everyone else of the joiner. A member is
        // only a Blaze id: the game shows them once it knows the user (UserSessions UserAdded,
        // as Blaze sends before a member it replicates), so that goes first.
        var member = MemberData(room, me);
        foreach (var (player, data) in room.Members.Where(m => Id(m.Player) != Id(me) && Sees(me, m.Player)).ToList())
            MemberJoinedLater(me, player, data);
        foreach (var other in others.Where(o => Sees(o, me))) MemberJoinedLater(other, me, member);
        PopulationChanged();
        // An observer is in no head count but its own: told it joined an empty room, its room
        // screen never finished loading.
        var snapshot = Snapshot(room);
        if (me.Observer != null) snapshot.mPopulation++;
        return (new JoinRoomResponse
        {
            mViewData = View(),
            mCategoryData = Categories[room.Data.mCategoryId],
            mRoomData = snapshot,
            mMemberData = member,
            mFailedCriteria = "",
            mMapVersion = 1
        }, others);
    }

    // ---- what the rest of the server asks ----

    // Everyone in a room (the room chat: MessagingComponent).
    public static List<ServerPlayer> PlayersOf(ulong roomId)
    {
        lock (Lock)
            return Rooms.TryGetValue((uint)roomId, out var r) ? r.Players.ToList() : new List<ServerPlayer>();
    }

    // The room a player is in (0: none).
    public static uint RoomIdOf(ServerPlayer player)
    {
        lock (Lock)
            return RoomOf(player)?.Data.mRoomId ?? 0;
    }

    // A player who signs off leaves their room and the room list.
    public static void PlayerLeft(ServerPlayer player)
    {
        lock (Lock)
        {
            ViewWatchers.Remove(Id(player));
            if (RoomOf(player) is { } room) Leave(room, player);
        }
    }

    // ---- commands ----

    // The room list opens (UPDT 1) or closes (0): the view, then (selectCategoryUpdates)
    // its categories and rooms.
    [BlazeCommand((ushort)RoomsComponentCommand.selectViewUpdates)]
    public Task<NullStruct> SelectViewUpdatesAsync(SelectViewUpdatesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        Logger.Info($"{me.UserIdentification.mName}: selectViewUpdates {request.mUpdates}");
        lock (Lock)
        {
            if (request.mUpdates == 0)
            {
                ViewWatchers.Remove(Id(me));
                return Task.FromResult(new NullStruct());
            }
            ViewWatchers.Add(Id(me));
            LaterInOrder(me, new() { (RoomsComponentNotification.RoomViewAddedNotification, View()) });
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.selectCategoryUpdates)]
    public Task<SelectCategoryUpdatesResponse> SelectCategoryUpdatesAsync(SelectCategoryUpdatesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        Logger.Info($"{me.UserIdentification.mName}: selectCategoryUpdates view {request.mViewId}");
        if (request.mViewId != ViewId) throw Error(Blaze3RpcError.ROOMS_ERR_UNKNOWN_VIEW);
        lock (Lock)
        {
            ViewWatchers.Add(Id(me));
            var list = new List<(RoomsComponentNotification, object)>();
            list.AddRange(Categories.Values.Select(c => (RoomsComponentNotification.RoomCategoryAddedNotification, (object)c)));
            list.AddRange(Rooms.Values.Select(r => (RoomsComponentNotification.RoomAddedNotification, (object)Snapshot(r, listed: true))));
            LaterInOrder(me, list);
        }
        return Task.FromResult(new SelectCategoryUpdatesResponse { mViewId = ViewId });
    }

    [BlazeCommand((ushort)RoomsComponentCommand.getViews)]
    public Task<NullStruct> GetViewsAsync(NullStruct request, BlazeRpcContext context)
    {
        Logger.Info($"{Me(context).UserIdentification.mName}: getViews");
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.joinRoom)]
    public Task<JoinRoomResponse> JoinRoomAsync(JoinRoomRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        Logger.Info($"{me.UserIdentification.mName}: joinRoom {request.mRoomId} (category {request.mCategoryId}, invited {request.mIsUserInvited})");
        lock (Lock)
        {
            // A room by its id, else (the game's OTP community play) the category's first room
            // with space.
            Room? room = request.mRoomId != 0 ? Rooms.GetValueOrDefault(request.mRoomId) : null;
            if (room == null && request.mCategoryId != 0)
                room = Rooms.Values.Where(r => r.Data.mCategoryId == request.mCategoryId)
                    .FirstOrDefault(r => r.Members.Count < r.Data.mCapacity);
            if (room == null) throw Error(Blaze3RpcError.ROOMS_ERR_NOT_FOUND);
            if (room.Data.mBannedUsers.Contains(Id(me))) throw Error(Blaze3RpcError.ROOMS_ERR_JOIN_BANNED);
            if (!string.IsNullOrEmpty(room.Data.mPassword) && room.Data.mPassword != (request.mPassword ?? "") &&
                room.Data.mHostUserId != Id(me) && !request.mIsUserInvited)
                throw Error(Blaze3RpcError.ROOMS_ERR_JOIN_WRONG_PASSWORD);
            return Task.FromResult(Join(room, me).Item1);
        }
    }

    [BlazeCommand((ushort)RoomsComponentCommand.leaveRoom)]
    public Task<LeaveRoomResponse> LeaveRoomAsync(LeaveRoomRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        Logger.Info($"{me.UserIdentification.mName}: leaveRoom {request.mRoomId}");
        lock (Lock)
        {
            var room = Rooms.GetValueOrDefault(request.mRoomId) ?? RoomOf(me);
            if (room == null) throw Error(Blaze3RpcError.ROOMS_ERR_NOT_MEMBER);
            var response = new LeaveRoomResponse { mRoomId = room.Data.mRoomId, mCategoryId = room.Data.mCategoryId };
            Leave(room, me);
            return Task.FromResult(response);
        }
    }

    // Create Room: a player's own room in the player rooms category, which they host.
    [BlazeCommand((ushort)RoomsComponentCommand.createRoom)]
    public Task<CreateRoomResponse> CreateRoomAsync(CreateRoomRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        var name = (request.mName ?? "").Trim();
        Logger.Info($"{me.UserIdentification.mName}: createRoom \"{name}\" (category {request.mCategoryId}, capacity {request.mCapacity}, " +
                    $"attribs {string.Join(",", (request.mRoomAttributes ?? new()).Select(a => a.Key + "=" + a.Value))})");
        lock (Lock)
        {
            if (name.Length == 0) throw Error(Blaze3RpcError.ROOMS_ERR_CREATE_BLANK_NAME);
            if (name.Length > 32) name = name[..32];
            if (Rooms.Values.Any(r => r.Data.mName.Equals(name, StringComparison.OrdinalIgnoreCase)))
                throw Error(Blaze3RpcError.ROOMS_ERR_CREATE_DUPLICATE_NAME);
            if (Rooms.Values.Count(r => r.Data.mIsUserCreated) >= MaxUserRooms) throw Error(Blaze3RpcError.ROOMS_ERR_CREATE_MAX_ROOMS);
            var category = Categories.TryGetValue(request.mCategoryId, out var c) && c.mIsUserCreated ? c.mCategoryId : UserCategory;
            var capacity = Math.Clamp(request.mCapacity <= 0 ? UserRoomCapacity : request.mCapacity, 2, UserRoomCapacity);
            // Every player room is a Team Play room (the lobby is Team Play's; Online Versus has its
            // own matchmaking), whatever game mode Create Room was left on.
            var attributes = new SortedDictionary<string, string>(request.mRoomAttributes ?? new());
            foreach (var (key, value) in RoomMeta("3")) attributes[key] = value;
            var room = AddRoom(category, name, capacity, me, request.mPassword ?? "", attributes);
            Logger.Info($"room {room.Data.mRoomId} \"{name}\" made by {me.UserIdentification.mName}");
            Later(Watchers().Where(p => Id(p) != Id(me)), RoomsComponentNotification.RoomAddedNotification, Snapshot(room, listed: true));
            var (joined, _) = Join(room, me);
            return Task.FromResult(new CreateRoomResponse
            {
                mViewData = joined.mViewData, mCategoryData = joined.mCategoryData,
                mRoomData = joined.mRoomData, mMemberData = joined.mMemberData
            });
        }
    }

    [BlazeCommand((ushort)RoomsComponentCommand.kickUser)]
    public Task<NullStruct> KickUserAsync(KickUserRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var room = Rooms.GetValueOrDefault(request.mRoomId) ?? throw Error(Blaze3RpcError.ROOMS_ERR_NOT_FOUND);
            if (room.Data.mHostUserId != Id(me)) throw Error(Blaze3RpcError.ROOMS_ERR_NO_PERMISSION);
            var target = room.Members.FirstOrDefault(m => Id(m.Player) == request.mUserId).Player
                         ?? throw Error(Blaze3RpcError.ROOMS_ERR_MEMBER_NOT_FOUND);
            if (request.mBanUser && !room.Data.mBannedUsers.Contains(request.mUserId)) room.Data.mBannedUsers.Add(request.mUserId);
            Later(room.Players, RoomsComponentNotification.RoomKick, new RoomMemberKicked { mRoomId = request.mRoomId, mUserId = request.mUserId });
            Leave(room, target, kicked: true);
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.transferRoomHost)]
    public Task<NullStruct> TransferRoomHostAsync(TransferRoomHostRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var room = Rooms.GetValueOrDefault(request.mRoomId) ?? throw Error(Blaze3RpcError.ROOMS_ERR_NOT_FOUND);
            if (room.Data.mHostUserId != Id(me)) throw Error(Blaze3RpcError.ROOMS_ERR_NO_PERMISSION);
            var target = room.Members.FirstOrDefault(m => Id(m.Player) == request.mUserId).Player
                         ?? throw Error(Blaze3RpcError.ROOMS_ERR_MEMBER_NOT_FOUND);
            room.Data.mHostUserId = Id(target);
            room.Data.mHostPersonaName = target.UserIdentification.mName;
            Later(room.Players, RoomsComponentNotification.RoomHostTransfer, new RoomHostTransfered { mRoomId = request.mRoomId, mUserId = Id(target) });
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.setRoomAttributes)]
    public Task<NullStruct> SetRoomAttributesAsync(SetRoomAttributesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var room = Rooms.GetValueOrDefault(request.mRoomId) ?? throw Error(Blaze3RpcError.ROOMS_ERR_NOT_FOUND);
            if (room.Members.All(m => Id(m.Player) != Id(me))) throw Error(Blaze3RpcError.ROOMS_ERR_NOT_MEMBER);
            // The server's own metadata stays (any member could switch the permanent lobby's Create
            // Match off for everyone), as createRoom keeps it, and a room holds MaxRoomAttributes keys.
            foreach (var (k, v) in request.mRoomAttributes ?? new())
                if (room.Data.mAttributes.ContainsKey(k) || room.Data.mAttributes.Count < MaxRoomAttributes)
                    room.Data.mAttributes[k] = v;
            foreach (var (key, value) in RoomMeta("3")) room.Data.mAttributes[key] = value;
            Later(room.Players, RoomsComponentNotification.RoomAttributesSet, new RoomAttributesSet
            {
                mRoomId = request.mRoomId, mRoomAttributes = new SortedDictionary<string, string>(room.Data.mAttributes)
            });
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.setMemberAttributes)]
    public Task<NullStruct> SetMemberAttributesAsync(SetMemberAttributesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var room = Rooms.GetValueOrDefault(request.mRoomId) ?? throw Error(Blaze3RpcError.ROOMS_ERR_NOT_FOUND);
            var who = request.mBlazeId != 0 ? request.mBlazeId : Id(me);
            if (who != Id(me) && room.Data.mHostUserId != Id(me)) throw Error(Blaze3RpcError.ROOMS_ERR_NO_PERMISSION);
            var at = room.Members.FindIndex(m => Id(m.Player) == who);
            if (at < 0) throw Error(Blaze3RpcError.ROOMS_ERR_MEMBER_NOT_FOUND);
            var member = room.Members[at].Member;
            foreach (var (k, v) in request.mMemberAttributes ?? new()) member.mMemberAttributes[k] = v;
            room.Members[at] = (room.Members[at].Player, member);
            Later(room.Players, RoomsComponentNotification.MemberAttributesSet, new MemberAttributesSet
            {
                mRoomId = request.mRoomId, mBlazeId = who, mMemberAttributes = new SortedDictionary<string, string>(member.mMemberAttributes)
            });
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.lookupRoomData)]
    public Task<LookupRoomDataList> LookupRoomDataAsync(LookupRoomDataRequest request, BlazeRpcContext context)
    {
        lock (Lock)
            return Task.FromResult(new LookupRoomDataList
            {
                mRoomDataList = (request.mRoomIdList ?? new()).Where(Rooms.ContainsKey).Select(id => Snapshot(Rooms[id])).ToList()
            });
    }

    [BlazeCommand((ushort)RoomsComponentCommand.toggleJoinedRoomNotifications)]
    public Task<NullStruct> ToggleJoinedRoomNotificationsAsync(ToggleRoomNotificationsRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)RoomsComponentCommand.checkEntryCriteria)]
    public Task<CheckEntryCriteriaResponse> CheckEntryCriteriaAsync(CheckEntryCriteriaRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new CheckEntryCriteriaResponse());
    }
}
