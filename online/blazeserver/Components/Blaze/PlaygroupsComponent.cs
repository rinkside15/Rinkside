using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Playgroups;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;
using static Blaze3SDK.Components.PlaygroupsComponentBase;

namespace Zamboni3.Components.Blaze;

// Playgroups (component 6): the party a player gathers before a game. EASHL's club
// "home group" (the club's dressing room) is one, keyed by the club. Its own server
// component for the reason ClubsComponent is: the SDK gives these commands no types.
internal class PlaygroupsComponent : BlazeServerComponent<PlaygroupsComponentCommand, PlaygroupsComponentNotification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    public PlaygroupsComponent() : base(PlaygroupsComponentBase.Id, PlaygroupsComponentBase.Name)
    {
    }

    private static readonly Dictionary<PlaygroupsComponentCommand, System.Reflection.MethodInfo> Commands =
        typeof(PlaygroupsComponent).GetMethods()
            .Select(m => (m, a: m.GetCustomAttributes(typeof(BlazeCommand), false).OfType<BlazeCommand>().FirstOrDefault()))
            .Where(x => x.a != null).ToDictionary(x => (PlaygroupsComponentCommand)x.a!.Id, x => x.m);

    public override Type GetCommandRequestType(PlaygroupsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.GetParameters()[0].ParameterType : typeof(NullStruct);

    public override Type GetCommandResponseType(PlaygroupsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.ReturnType.GetGenericArguments()[0] : typeof(NullStruct);

    public override Type GetCommandErrorResponseType(PlaygroupsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(PlaygroupsComponentNotification notification) =>
        PlaygroupsComponentBase.GetNotificationType(notification);

    private const MemberPermissions Leader = MemberPermissions.DestroyPlaygroup | MemberPermissions.JoinGame |
                                             MemberPermissions.KickPlaygroupMember | MemberPermissions.ModifyPlaygroupAttributes |
                                             MemberPermissions.ModifyPlaygroupJoinControls;

    private class Playgroup
    {
        public PlaygroupInfo Info;
        public readonly List<(ServerPlayer Player, PlaygroupMemberInfo Info)> Members = new();
        public IEnumerable<ServerPlayer> Players => Members.Select(m => m.Player);
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<uint, Playgroup> Groups = new();
    private static uint _nextId = 1;

    private static BlazeRpcException Error(Blaze3RpcError error) => new(error);

    // A room's attributes for the log (lineup, practice type, a member's pro card; no chat).
    private static string Attrs(SortedDictionary<string, string>? attributes) =>
        string.Join(",", (attributes ?? new()).Select(a => a.Key + "=" + (a.Value.Length > 60 ? a.Value[..60] + "..." : a.Value)));

    private static ServerPlayer Me(BlazeRpcContext context) =>
        ServerManager.GetServerPlayerByConnectionId(context.Connection.ID) ?? throw Error(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);

    private static long Id(ServerPlayer p) => p.UserIdentification.mBlazeId;

    private static Playgroup Find(uint id) =>
        Groups.TryGetValue(id, out var g) ? g : throw Error(Blaze3RpcError.PLAYGROUPS_ERR_GROUP_NOT_FOUND);

    private static bool IsMember(Playgroup group, ServerPlayer me) => group.Members.Any(m => Id(m.Player) == Id(me));

    // A group the caller is in: group ids count up from 1, so anyone could change any club's room.
    private static Playgroup FindMine(uint id, ServerPlayer me)
    {
        var group = Find(id);
        return IsMember(group, me) ? group : throw Error(Blaze3RpcError.PLAYGROUPS_ERR_NOT_IN_GROUP);
    }

    // Notifications go out after the command's answer, as the game expects.
    private static void Later(Func<Task> send) => _ = Task.Run(async () =>
    {
        await Task.Delay(50);
        try { await send(); }
        catch (Exception e) { Logger.Warn($"playgroups: {e.Message}"); }
    });

    private static void ToAll(IEnumerable<ServerPlayer> players, Func<ServerPlayer, Task> send)
    {
        var list = players.ToList();
        Later(async () => { foreach (var p in list) await send(p); });
    }

    // Adds the player (or finds them already in) and tells everyone: the joiner gets the
    // whole playgroup, the others the new member.
    private static PlaygroupInfo Join(Playgroup group, ServerPlayer me)
    {
        if (group.Members.Any(m => Id(m.Player) == Id(me))) return group.Info;
        if (group.Info.mMaxMembers > 0 && group.Members.Count >= group.Info.mMaxMembers)
            throw Error(Blaze3RpcError.PLAYGROUPS_ERR_GROUP_FULL);
        var slot = (byte)Enumerable.Range(0, 256).First(s => group.Members.All(m => m.Info.mSlotId != s));
        var member = new PlaygroupMemberInfo
        {
            mJoinTime = (uint)Util.TimeNow(), mMemberAttributes = new SortedDictionary<string, string>(),
            mNetworkAddress = me.ExtendedData.mAddress,
            mPermissions = Id(me) == group.Info.mOwnerBlazeId ? Leader : MemberPermissions.JoinGame,
            mSlotId = slot, mUser = me.UserIdentification
        };
        var others = group.Players.ToList();
        group.Members.Add((me, member));
        var info = group.Info;
        var members = group.Members.Select(m => m.Info).ToList();
        Logger.Info($"playgroup {info.mId} \"{info.mName}\": {me.UserIdentification.mName} joined ({members.Count})");
        Later(() => PlaygroupsComponentBase.Server.NotifyJoinPlaygroupAsync(me.BlazeServerConnection, new NotifyJoinPlaygroup
        {
            mJoiningBlazeId = Id(me), mPlaygroupInfo = info, mPlaygroupMemberInfos = members
        }));
        ToAll(others, p => PlaygroupsComponentBase.Server.NotifyMemberJoinedPlaygroupAsync(p.BlazeServerConnection, new NotifyMemberJoinedPlaygroup
        {
            mPlaygroupId = info.mId, mPlaygroupMemberInfo = member
        }));
        if (others.Count > 0)
        {
            ResendState(group, me, 500);
            ResendState(group, me, 2000);
        }
        return info;
    }

    // A joiner's dressing room (EASHL practice and seasons) went on loading until some other
    // member or the room changed an attribute: prod 2026-11-01, a third member waited 26-59 s,
    // until another one left and the room changed hands. The joiner is told the room's
    // attributes and every other member's again, as the updates it waits for. They repeat
    // what everyone already has.
    private static void ResendState(Playgroup group, ServerPlayer joiner, int delayMs) => _ = Task.Run(async () =>
    {
        await Task.Delay(delayMs);
        NotifyPlaygroupAttributesSet room;
        List<NotifyMemberAttributesSet> members;
        lock (Lock)
        {
            if (!Groups.ContainsValue(group) || group.Members.All(m => Id(m.Player) != Id(joiner))) return;
            room = new NotifyPlaygroupAttributesSet
            {
                mPlaygroupId = group.Info.mId,
                mPlaygroupAttributes = new SortedDictionary<string, string>(group.Info.mPlaygroupAttributes ?? new())
            };
            members = group.Members.Where(m => Id(m.Player) != Id(joiner)).Select(m => new NotifyMemberAttributesSet
            {
                mBlazeId = Id(m.Player), mPlaygroupId = group.Info.mId,
                mMemberAttributes = new SortedDictionary<string, string>(m.Info.mMemberAttributes ?? new())
            }).ToList();
        }
        try
        {
            await PlaygroupsComponentBase.Server.NotifyPlaygroupAttributesSetAsync(joiner.BlazeServerConnection, room);
            foreach (var m in members)
                await PlaygroupsComponentBase.Server.NotifyMemberAttributesSetAsync(joiner.BlazeServerConnection, m);
            Logger.Info($"playgroup {room.mPlaygroupId}: room state sent again to {joiner.UserIdentification.mName} ({members.Count} members)");
        }
        catch (Exception e) { Logger.Warn($"playgroups: {e.Message}"); }
    });

    // Takes the player out; a leader who goes hands the playgroup to the longest member, and
    // the last one out closes it.
    private static void Remove(Playgroup group, long userId, PlaygroupMemberRemoveReason reason)
    {
        var at = group.Members.FindIndex(m => Id(m.Player) == userId);
        if (at < 0) return;
        var gone = group.Members[at].Player;
        group.Members.RemoveAt(at);
        var id = group.Info.mId;
        Logger.Info($"playgroup {id}: {gone.UserIdentification.mName} left ({group.Members.Count})");
        if (group.Members.Count == 0)
        {
            Groups.Remove(id);
            return;
        }
        ToAll(group.Players.Append(gone), p => PlaygroupsComponentBase.Server.NotifyMemberRemovedFromPlaygroupAsync(p.BlazeServerConnection, new NotifyMemberRemoveFromPlaygroup
        {
            mBlazeId = userId, mPlaygroupId = id, mReason = reason
        }));
        if (group.Info.mOwnerBlazeId != userId) return;
        var (leader, leaderInfo) = group.Members[0];
        group.Info.mOwnerBlazeId = Id(leader);
        group.Info.mHostSlotId = leaderInfo.mSlotId;
        group.Info.mHostNetworkAddress = leader.ExtendedData.mAddress;
        leaderInfo.mPermissions = Leader;
        group.Members[0] = (leader, leaderInfo);
        ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyLeaderChangeAsync(p.BlazeServerConnection, new NotifyLeaderChange
        {
            mNewHostSlotId = leaderInfo.mSlotId, mNewLeaderId = Id(leader), mPlaygroupId = id
        }));
        ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyMemberPermissionsChangeAsync(p.BlazeServerConnection, new NotifyMemberPermissionsChange
        {
            mBlazeId = Id(leader), mPermissions = Leader, mPlaygroupId = id
        }));
    }

    // A player who signs off leaves every playgroup they were in.
    // Everyone in a playgroup (a club's dressing room), for a game its leader finds.
    public static List<ServerPlayer> PlayersOf(ulong groupId)
    {
        lock (Lock)
            return Groups.TryGetValue((uint)groupId, out var g) ? g.Players.ToList() : new List<ServerPlayer>();
    }

    public static void PlayerLeft(ServerPlayer player)
    {
        lock (Lock)
            foreach (var group in Groups.Values.ToList())
                if (group.Members.Any(m => ReferenceEquals(m.Player, player)))
                    Remove(group, Id(player), PlaygroupMemberRemoveReason.PLAYGROUP_MEMBER_REMOVE_REASON_DISCONNECTED);
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.createPlaygroup)]
    public Task<JoinPlaygroupResponse> CreatePlaygroupAsync(CreatePlaygroupRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        var info = request.mPlaygroupInfo;
        lock (Lock)
        {
            // A club's home group is one per club: the game asks to join it if it is there.
            if (request.mJoinIfExists && !string.IsNullOrEmpty(info.mUniqueKey))
            {
                var existing = Groups.Values.FirstOrDefault(g => g.Info.mUniqueKey == info.mUniqueKey);
                if (existing != null) return Task.FromResult(new JoinPlaygroupResponse { mPlaygroupInfo = Join(existing, me) });
            }
            info.mId = _nextId++;
            info.mOwnerBlazeId = Id(me);
            info.mHostSlotId = 0;
            info.mHostNetworkAddress = me.ExtendedData.mAddress;
            if (string.IsNullOrEmpty(info.mUUID)) info.mUUID = Guid.NewGuid().ToString();
            info.mPlaygroupAttributes ??= new SortedDictionary<string, string>();
            var group = new Playgroup { Info = info };
            Groups[info.mId] = group;
            Logger.Info($"playgroup {info.mId} \"{info.mName}\" ({info.mUniqueKey}) made by {me.UserIdentification.mName}");
            return Task.FromResult(new JoinPlaygroupResponse { mPlaygroupInfo = Join(group, me) });
        }
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.joinPlaygroup)]
    public Task<JoinPlaygroupResponse> JoinPlaygroupAsync(JoinPlaygroupRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = Groups.TryGetValue(request.mId, out var g) ? g
                : Groups.Values.FirstOrDefault(x => !string.IsNullOrEmpty(request.mUniqueKey) && x.Info.mUniqueKey == request.mUniqueKey)
                  ?? throw Error(Blaze3RpcError.PLAYGROUPS_ERR_GROUP_NOT_FOUND);
            if (group.Info.mPlaygroupJoinability == PlaygroupJoinability.PLAYGROUP_CLOSED &&
                group.Members.All(m => Id(m.Player) != Id(me)))
                throw Error(Blaze3RpcError.PLAYGROUPS_ERR_GROUP_CLOSED);
            return Task.FromResult(new JoinPlaygroupResponse { mPlaygroupInfo = Join(group, me) });
        }
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.leavePlaygroup)]
    public Task<NullStruct> LeavePlaygroupAsync(LeavePlaygroupRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
            if (Groups.TryGetValue(request.mPlaygroupId, out var group))
                Remove(group, Id(me), PlaygroupMemberRemoveReason.PLAYGROUP_MEMBER_REMOVE_REASON_DEFAULT);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.destroyPlaygroup)]
    public Task<NullStruct> DestroyPlaygroupAsync(DestroyPlaygroupRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            if (!Groups.TryGetValue(request.mId, out var group)) return Task.FromResult(new NullStruct());
            if (group.Info.mOwnerBlazeId != Id(me)) throw Error(Blaze3RpcError.PLAYGROUPS_ERR_NOT_AUTHORIZED);
            Groups.Remove(request.mId);
            ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyDestroyPlaygroupAsync(p.BlazeServerConnection, new NotifyDestroyPlaygroup
            {
                mId = request.mId, mReason = PlaygroupDestroyReason.PLAYGROUP_DESTROY_REASON_DEFAULT
            }));
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.setPlaygroupAttributes)]
    public Task<NullStruct> SetPlaygroupAttributesAsync(SetPlaygroupAttributesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = FindMine(request.mPlaygroupId, me);
            foreach (var (k, v) in request.mPlaygroupAttributes ?? new SortedDictionary<string, string>())
                group.Info.mPlaygroupAttributes[k] = v;
            Logger.Info($"playgroup {request.mPlaygroupId}: attributes {Attrs(request.mPlaygroupAttributes)}");
            var attributes = new SortedDictionary<string, string>(group.Info.mPlaygroupAttributes);
            ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyPlaygroupAttributesSetAsync(p.BlazeServerConnection, new NotifyPlaygroupAttributesSet
            {
                mPlaygroupAttributes = attributes, mPlaygroupId = request.mPlaygroupId
            }));
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.setMemberAttributes)]
    public Task<NullStruct> SetMemberAttributesAsync(SetMemberAttributesRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = FindMine(request.mPlaygroupId, me);
            var who = request.mBlazeId != 0 ? request.mBlazeId : Id(me);
            // Another member's entry is the leader's to set.
            if (who != Id(me) && group.Info.mOwnerBlazeId != Id(me)) throw Error(Blaze3RpcError.PLAYGROUPS_ERR_NOT_AUTHORIZED);
            var at = group.Members.FindIndex(m => Id(m.Player) == who);
            if (at < 0) throw Error(Blaze3RpcError.PLAYGROUPS_ERR_NOT_IN_GROUP);
            var member = group.Members[at].Info;
            member.mMemberAttributes ??= new SortedDictionary<string, string>();
            group.Members[at] = (group.Members[at].Player, member);
            foreach (var (k, v) in request.mMemberAttributes ?? new SortedDictionary<string, string>())
                member.mMemberAttributes[k] = v;
            Logger.Info($"playgroup {request.mPlaygroupId}: {group.Members[at].Player.UserIdentification.mName} sets {Attrs(request.mMemberAttributes)}");
            var attributes = new SortedDictionary<string, string>(member.mMemberAttributes);
            ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyMemberAttributesSetAsync(p.BlazeServerConnection, new NotifyMemberAttributesSet
            {
                mBlazeId = who, mMemberAttributes = attributes, mPlaygroupId = request.mPlaygroupId
            }));
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.kickPlaygroupMember)]
    public Task<NullStruct> KickPlaygroupMemberAsync(KickPlaygroupMemberRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = Find(request.mPlaygroupId);
            if (group.Info.mOwnerBlazeId != Id(me)) throw Error(Blaze3RpcError.PLAYGROUPS_ERR_NOT_AUTHORIZED);
            Remove(group, request.mBlazeId, PlaygroupMemberRemoveReason.PLAYGROUP_MEMBER_REMOVE_REASON_KICKED);
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.setPlaygroupJoinControls)]
    public Task<NullStruct> SetPlaygroupJoinControlsAsync(SetJoinControlsRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = FindMine(request.mPlaygroupId, me);
            group.Info.mPlaygroupJoinability = request.mPlaygroupJoinability;
            ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyJoinControlsChangeAsync(p.BlazeServerConnection, new NotifyJoinControlsChange
            {
                mPlaygroupId = request.mPlaygroupId, mPlaygroupJoinability = request.mPlaygroupJoinability
            }));
        }
        return Task.FromResult(new NullStruct());
    }

    // The leader's game made the playgroup's Xbox session: the members get it to join.
    [BlazeCommand((ushort)PlaygroupsComponentCommand.finalizePlaygroupCreation)]
    public Task<NullStruct> FinalizePlaygroupCreationAsync(UpdatePlaygroupSessionRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = FindMine(request.mId, me);
            if (request.mXnetSession is { Length: > 0 })
            {
                group.Info.mXnetNonce = request.mXnetNonce;
                group.Info.mXnetSession = request.mXnetSession;
            }
            var info = group.Info;
            ToAll(group.Players, p => PlaygroupsComponentBase.Server.NotifyXboxSessionInfoAsync(p.BlazeServerConnection, new NotifyXboxSessionInfo
            {
                mId = info.mId, mUsesPresence = info.mHasPresence, mXnetNonce = info.mXnetNonce, mXnetSession = info.mXnetSession
            }));
        }
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.lookupPlaygroupInfo)]
    public Task<LookupPlaygroupInfoList> LookupPlaygroupInfoAsync(LookupPlaygroupInfoRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
            return Task.FromResult(new LookupPlaygroupInfoList
            {
                mPlaygroupInfoList = (request.mPlaygroupIdList ?? new List<uint>())
                    .Where(Groups.ContainsKey).Select(id => Visible(Groups[id], me)).ToList()
            });
    }

    // The leader's address (its public one: UserSessionsComponent.SetPublicAddress) only to the
    // group's members, who get it on joining anyway.
    private static PlaygroupInfo Visible(Playgroup group, ServerPlayer me)
    {
        var info = group.Info;
        if (!IsMember(group, me)) info.mHostNetworkAddress = null;
        return info;
    }

    [BlazeCommand((ushort)PlaygroupsComponentCommand.resetPlaygroupSession)]
    public Task<ResetPlaygroupSessionResponse> ResetPlaygroupSessionAsync(ResetPlaygroupSessionRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        lock (Lock)
        {
            var group = Find(request.mId);
            // Answered for anyone signed in, as before; only a member changes the group.
            if (IsMember(group, me)) group.Info.mHasPresence = request.mUsesPresence;
            return Task.FromResult(new ResetPlaygroupSessionResponse { mId = request.mId, mSessionChanging = false });
        }
    }
}
