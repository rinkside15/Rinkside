using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.Clubs;
using Blaze3SDK.Components;
using BlazeCommon;
using NLog;
using Tdf;
using static Blaze3SDK.Components.ClubsComponentBase;

namespace Zamboni3.Components.Blaze;

// EA SPORTS Hockey League's clubs (component 11; the clubs themselves are in Clubs.cs). Its
// own server component rather than ClubsComponentBase.Server: the SDK gives most of the
// club commands no request type, and a command can be declared only once.
internal class ClubsComponent : BlazeServerComponent<ClubsComponentCommand, ClubsComponentNotification, Blaze3RpcError>
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    // A club, as a player's session carries it (UserSessionExtendedData.ULST).
    public static readonly BlazeObjectType ClubType = new(ClubsComponentBase.Id, 1);

    public ClubsComponent() : base(ClubsComponentBase.Id, ClubsComponentBase.Name)
    {
    }

    // The types of this component's commands are its methods' own.
    private static readonly Dictionary<ClubsComponentCommand, System.Reflection.MethodInfo> Commands =
        typeof(ClubsComponent).GetMethods()
            .Select(m => (m, a: m.GetCustomAttributes(typeof(BlazeCommand), false).OfType<BlazeCommand>().FirstOrDefault()))
            .Where(x => x.a != null).ToDictionary(x => (ClubsComponentCommand)x.a!.Id, x => x.m);

    public override Type GetCommandRequestType(ClubsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.GetParameters()[0].ParameterType : typeof(NullStruct);

    public override Type GetCommandResponseType(ClubsComponentCommand command) =>
        Commands.TryGetValue(command, out var m) ? m.ReturnType.GetGenericArguments()[0] : typeof(NullStruct);

    public override Type GetCommandErrorResponseType(ClubsComponentCommand command) => typeof(NullStruct);

    public override Type GetNotificationType(ClubsComponentNotification notification) =>
        ClubsComponentBase.GetNotificationType(notification);

    private static BlazeRpcException Error(Blaze3RpcError error) => new(error);

    private static ServerPlayer Me(BlazeRpcContext context) =>
        ServerManager.GetServerPlayerByConnectionId(context.Connection.ID) ?? throw Error(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);

    private static long Id(ServerPlayer p) => p.UserIdentification.mBlazeId;

    private static void RequireDatabase()
    {
        if (!Clubs.Enabled) throw Error(Blaze3RpcError.ERR_SYSTEM);
    }

    // The player's membership in this club (CLUBS_ERR_USER_NOT_MEMBER otherwise), at least `at` rank.
    private static Clubs.Member Membership(ServerPlayer me, uint clubId, MembershipStatus at = MembershipStatus.CLUBS_MEMBER)
    {
        var m = Clubs.MemberOf(Id(me));
        if (m == null || m.ClubId != clubId) throw Error(Blaze3RpcError.CLUBS_ERR_USER_NOT_MEMBER);
        if (m.Status < at) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        return m;
    }

    private static ClubMember ToBlaze(Clubs.Member m) => new()
    {
        mBlazeId = m.UserId, mPersona = m.Name, mMembershipStatus = m.Status, mMembershipSinceTime = m.Since,
        mMetaData = Clubs.MemberMetadata(m),
        mOnlineStatus = ServerManager.GetServerPlayerByUserId(m.UserId) != null || ServerManager.GetServerPlayers().Values
            .Any(p => p.UserIdentification.mBlazeId == m.UserId)
            ? MemberOnlineStatus.CLUBS_MEMBER_ONLINE_INTERACTIVE
            : MemberOnlineStatus.CLUBS_MEMBER_OFFLINE
    };

    private static ServerPlayer? Online(long userId) =>
        ServerManager.GetServerPlayers().Values.FirstOrDefault(p => p.UserIdentification.mBlazeId == userId);

    // A player's session tells everyone which club the player is in (0: none).
    public static void SetSessionClub(ServerPlayer player, uint clubId)
    {
        var id = Id(player);
        if (clubId == 0) Clubs.OnlineClub.TryRemove(id, out _);
        else Clubs.OnlineClub[id] = clubId;
        var data = player.ExtendedData;
        data.mBlazeObjectIdList = (data.mBlazeObjectIdList ?? new List<BlazeObjectId>())
            .Where(o => o.Type.Component != ClubsComponentBase.Id).ToList();
        if (clubId != 0) data.mBlazeObjectIdList.Add(new BlazeObjectId(clubId, ClubType));
        player.ExtendedData = data;
        var update = new UserSessionExtendedDataUpdate { mExtendedData = data, mUserId = player.UserIdentification.mAccountId };
        foreach (var p in ServerManager.GetServerPlayers().Values)
            _ = UserSessionsBase.Server.NotifyUserSessionExtendedDataUpdateAsync(p.BlazeServerConnection, update);
    }

    // At login: the player's club, if any, into the session.
    public static void PlayerLoggedIn(ServerPlayer player)
    {
        if (!Clubs.Enabled) return;
        try
        {
            var m = Clubs.MemberOf(Id(player));
            if (m != null) SetSessionClub(player, m.ClubId);
        }
        catch (Exception e)
        {
            Logger.Warn($"Clubs: {player.UserIdentification.mName}'s club: {e.Message}");
        }
    }

    private static void SessionClubChanged(long userId, uint clubId)
    {
        var p = Online(userId);
        if (p != null) SetSessionClub(p, clubId);
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getClubsComponentSettings)]
    public Task<ClubsComponentSettings> GetClubsComponentSettingsAsync(NullStruct request, BlazeRpcContext context)
    {
        return Task.FromResult(new ClubsComponentSettings
        {
            mClubDivisionSize = 100, mMaxEvents = 50, mMaxRivalsPerClub = 0, mPurgeHour = 4,
            mSeasonRolloverTime = 0, mSeasonStartTime = 0,
            mAwardSettings = new List<AwardSettings>(), mRecordSettings = new List<RecordSettings>(),
            mDomainList = new List<ClubDomain>
            {
                new()
                {
                    mClubDomainId = Clubs.Domain, mDomainName = "NHL", mAllowMemberToRetrievePassword = true,
                    mMaxGMsPerClub = Clubs.MaxGms, mMaxInactiveDaysPerClub = 0, mMaxInvitationsPerUserOrClub = 50,
                    mMaxMembersPerClub = Clubs.MaxMembers, mMaxMembershipsPerUser = 1, mMaxNewsItemsPerClub = 50,
                    mTrackMembershipInUED = true
                }
            }
        });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.GetClubsComponentInfo)]
    public Task<GetClubsComponentInfoResponse> GetClubsComponentInfoAsync(NullStruct request, BlazeRpcContext context)
    {
        var (clubs, members) = Clubs.Enabled ? Clubs.Counts() : (0u, 0u);
        return Task.FromResult(new GetClubsComponentInfoResponse
        {
            mClubsComponentInfo = new ClubsComponentInfo
            {
                mClubsCount = clubs, mMembersCount = members,
                mClubsByDomain = new SortedDictionary<uint, uint> { [Clubs.Domain] = clubs },
                mMembersByDomain = new SortedDictionary<uint, uint> { [Clubs.Domain] = members }
            }
        });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.createClub)]
    public Task<CreateClubResponse> CreateClubAsync(CreateClubRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        var name = (request.mName ?? "").Trim();
        if (name.Length == 0) throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUBNAME_EMPTY);
        if (name.Length > 30) throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUBNAME_SIZE);
        if (Clubs.MemberOf(Id(me)) != null) throw Error(Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        if (Clubs.NameTaken(name)) throw Error(Blaze3RpcError.CLUBS_ERR_CLUB_NAME_IN_USE);
        var clubId = Clubs.Create(name, request.mClubSettings, request.mTagList, Id(me), me.UserIdentification.mName);
        SetSessionClub(me, clubId);
        return Task.FromResult(new CreateClubResponse { mClubId = clubId });
    }

    // A club's password goes to its own members only (mAllowMemberToRetrievePassword): anyone
    // else read it from a club listing and joined with it.
    private static List<Club> WithoutPasswords(List<Club> clubs, ServerPlayer me)
    {
        var mine = Clubs.MemberOf(Id(me))?.ClubId;
        for (var i = 0; i < clubs.Count; i++)
        {
            var club = clubs[i];
            if (club.mClubId == mine) continue;
            var settings = club.mClubSettings;
            settings.mPassword = "";
            club.mClubSettings = settings;
            clubs[i] = club;
        }
        return clubs;
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getClubs)]
    public Task<GetClubsResponse> GetClubsAsync(GetClubsRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        if (!Clubs.Enabled) return Task.FromResult(new GetClubsResponse { mClubList = new List<Club>() });
        var clubs = WithoutPasswords(Clubs.Get(request.mClubIdList ?? new List<uint>()), me);
        return Task.FromResult(new GetClubsResponse { mClubList = clubs, mTotalCount = (uint)clubs.Count });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.findClubs)]
    public Task<FindClubsResponse> FindClubsAsync(FindClubsRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        if (!Clubs.Enabled) return Task.FromResult(new FindClubsResponse { mClubList = new List<Club>() });
        var (clubs, total) = Clubs.Find(request);
        return Task.FromResult(new FindClubsResponse { mClubList = WithoutPasswords(clubs, me), mTotalCount = total });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.findClubs2)]
    public Task<FindClubsResponse> FindClubs2Async(FindClubs2Request request, BlazeRpcContext context)
    {
        return FindClubsAsync(request.mParams, context);
    }

    // The async finds: the count first, then each club as a notification.
    [BlazeCommand((ushort)ClubsComponentCommand.findClubsAsync)]
    public Task<FindClubsAsyncResponse> FindClubsAsyncAsync(FindClubsRequest request, BlazeRpcContext context)
    {
        var me = Me(context);
        var (clubs, total) = Clubs.Enabled ? Clubs.Find(request) : (new List<Club>(), 0u);
        clubs = WithoutPasswords(clubs, me);
        var sequence = context.MsgNum;
        var connection = context.BlazeConnection;
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            foreach (var club in clubs)
                await Server.NotifyFindClubsAsyncNotificationAsync(connection, new FindClubsAsyncResult { mClub = club, mSequenceID = sequence });
        });
        return Task.FromResult(new FindClubsAsyncResponse { mCount = (uint)clubs.Count, mTotalCount = total, mSequenceID = sequence });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.findClubs2Async)]
    public Task<FindClubsAsyncResponse> FindClubs2AsyncAsync(FindClubs2Request request, BlazeRpcContext context)
    {
        return FindClubsAsyncAsync(request.mParams, context);
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getMembers)]
    public Task<GetMembersResponse> GetMembersAsync(GetMembersRequest request, BlazeRpcContext context)
    {
        Me(context);
        var members = Members(request);
        return Task.FromResult(new GetMembersResponse { mClubMemberList = members, mTotalCount = (uint)members.Count });
    }

    private static List<ClubMember> Members(GetMembersRequest request)
    {
        if (!Clubs.Enabled) return new List<ClubMember>();
        var members = Clubs.Members(request.mClubId).Where(m => request.mMemberType switch
        {
            MemberTypeFilter.GM_MEMBERS => m.Status > MembershipStatus.CLUBS_MEMBER,
            MemberTypeFilter.NON_GM_MEMBERS => m.Status == MembershipStatus.CLUBS_MEMBER,
            _ => true
        });
        if (!string.IsNullOrEmpty(request.mPersonaNamePattern))
            members = members.Where(m => m.Name.Contains(request.mPersonaNamePattern.Trim('*', '%'), StringComparison.OrdinalIgnoreCase));
        var count = request.mMaxResultCount == 0 ? Clubs.MaxMembers : (int)request.mMaxResultCount;
        return members.Skip((int)request.mOffset).Take(count).Select(ToBlaze).ToList();
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getMembersAsync)]
    public Task<GetMembersAsyncResponse> GetMembersAsyncAsync(GetMembersRequest request, BlazeRpcContext context)
    {
        Me(context);
        var members = Members(request);
        var sequence = context.MsgNum;
        var connection = context.BlazeConnection;
        _ = Task.Run(async () =>
        {
            await Task.Delay(50);
            foreach (var member in members)
                await Server.NotifyGetMembersAsyncNotificationAsync(connection, new GetMembersAsyncResult { mClubMember = member, mSequenceID = sequence });
        });
        return Task.FromResult(new GetMembersAsyncResponse { mCount = (uint)members.Count, mTotalCount = (uint)members.Count, mSequenceID = sequence });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getClubMembershipForUsers)]
    public Task<GetClubMembershipForUsersResponse> GetClubMembershipForUsersAsync(GetClubMembershipForUsersRequest request, BlazeRpcContext context)
    {
        Me(context);
        var map = new SortedDictionary<long, ClubMemberships>();
        if (Clubs.Enabled && request.mBlazeIdList is { Count: > 0 })
        {
            var members = Clubs.MembersOf(request.mBlazeIdList);
            var clubs = Clubs.Get(members.Select(m => m.ClubId).Distinct()).ToDictionary(c => c.mClubId);
            foreach (var m in members)
                map[m.UserId] = new ClubMemberships
                {
                    mClubMembershipList = new List<ClubMembership>
                    {
                        new()
                        {
                            mClubDomainId = Clubs.Domain, mClubId = m.ClubId, mClubMember = ToBlaze(m),
                            mClubName = clubs.TryGetValue(m.ClubId, out var c) ? c.mName : ""
                        }
                    }
                };
        }
        return Task.FromResult(new GetClubMembershipForUsersResponse { mMembershipMap = map });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.updateClubSettings)]
    public Task<NullStruct> UpdateClubSettingsAsync(UpdateClubSettingsRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        Clubs.UpdateSettings(request.mClubId, request.mClubSettings, request.mTagList);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.changeClubStrings)]
    public Task<NullStruct> ChangeClubStringsAsync(ChangeClubStringsRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        var name = (request.mName ?? "").Trim();
        if (name.Length > 0 && name != club.mName)
        {
            if (name.Length > 30) throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUBNAME_SIZE);
            if (Clubs.NameTaken(name, request.mClubId)) throw Error(Blaze3RpcError.CLUBS_ERR_CLUB_NAME_IN_USE);
            Clubs.Rename(request.mClubId, name);
        }
        var settings = club.mClubSettings;
        if (request.mDescription != null) settings.mDescription = request.mDescription;
        if (!string.IsNullOrEmpty(request.mNonUniqueName)) settings.mNonUniqueName = request.mNonUniqueName;
        Clubs.UpdateSettings(request.mClubId, settings, null);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.setMetadata)]
    public Task<NullStruct> SetMetadataAsync(SetMetadataRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        var settings = club.mClubSettings;
        settings.mMetaData = request.mMetaData;
        settings.mMetaDataType = request.mMetaDataType;
        Clubs.UpdateSettings(request.mClubId, settings, null);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.setMetadata2)]
    public Task<NullStruct> SetMetadata2Async(SetMetadataRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        var settings = club.mClubSettings;
        settings.mMetaData2 = request.mMetaData;
        settings.mMetaDataType2 = request.mMetaDataType;
        Clubs.UpdateSettings(request.mClubId, settings, null);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.updateMemberMetadata)]
    public Task<NullStruct> UpdateMemberMetadataAsync(UpdateMemberMetadataRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        Membership(me, request.mClubId);
        Clubs.SetMemberMetadata(Id(me), request.mMetaData);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.updateMemberOnlineStatus)]
    public Task<NullStruct> UpdateMemberOnlineStatusAsync(UpdateMemberOnlineStatusRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }

    // --- joining ---

    private static void CheckRoom(uint clubId)
    {
        if (Clubs.Members(clubId).Count >= Clubs.MaxMembers) throw Error(Blaze3RpcError.CLUBS_ERR_CLUB_FULL);
    }

    private static void CheckPassword(ClubSettings settings, string? password)
    {
        if (settings.mHasPassword && !string.IsNullOrEmpty(settings.mPassword) && settings.mPassword != (password ?? ""))
            throw Error(Blaze3RpcError.CLUBS_ERR_WRONG_PASSWORD);
    }

    [BlazeCommand((ushort)ClubsComponentCommand.joinClub)]
    public Task<NullStruct> JoinClubAsync(JoinClubRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        var current = Clubs.MemberOf(Id(me));
        if (current != null)
            throw Error(current.ClubId == request.mClubId ? Blaze3RpcError.CLUBS_ERR_ALREADY_MEMBER : Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        if (club.mClubSettings.mJoinAcceptance == RequestorAcceptance.CLUB_ACCEPT_NONE)
            throw Error(Blaze3RpcError.CLUBS_ERR_JOIN_DISABLED);
        CheckPassword(club.mClubSettings, request.mPassword);
        CheckRoom(request.mClubId);
        Clubs.AddMember(request.mClubId, Id(me), me.UserIdentification.mName);
        SetSessionClub(me, request.mClubId);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.sendPetition)]
    public Task<NullStruct> SendPetitionAsync(SendPetitionRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        if (Clubs.MemberOf(Id(me)) is { } current)
            throw Error(current.ClubId == request.mClubId ? Blaze3RpcError.CLUBS_ERR_ALREADY_MEMBER : Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        if (club.mClubSettings.mPetitionAcceptance == RequestorAcceptance.CLUB_ACCEPT_NONE)
            throw Error(Blaze3RpcError.CLUBS_ERR_PETITION_DISABLED);
        if (Clubs.Messages("m.type = 1 AND m.club_id = @c AND m.sender_id = @u", ("c", (long)request.mClubId), ("u", Id(me))).Count > 0)
            throw Error(Blaze3RpcError.CLUBS_ERR_PETITION_ALREADY_SENT);
        CheckPassword(club.mClubSettings, request.mPassword);
        Clubs.Send(MessageType.CLUBS_PETITION, request.mClubId, Id(me), me.UserIdentification.mName, 0, club.mName);
        return Task.FromResult(new NullStruct());
    }

    // NHL 16's "Send A Join Request" (joinOrPetitionClub, 3310; not in the SDK's list):
    // joins when the club lets anyone join, else leaves a petition for its GMs.
    public const ushort JoinOrPetitionClub = 3310;

    [BlazeCommand(JoinOrPetitionClub)]
    public async Task<JoinOrPetitionClubResponse> JoinOrPetitionClubAsync(JoinOrPetitionClubRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var club = Clubs.Get(request.mClubId) ?? throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        var settings = club.mClubSettings;
        // The request carries no password: a password club answers CLUBS_ERR_WRONG_PASSWORD (it
        // used to be given the club's own, so the password kept nobody out).
        if (settings.mJoinAcceptance == RequestorAcceptance.CLUB_ACCEPT_ALL)
        {
            await JoinClubAsync(new JoinClubRequest { mClubId = request.mClubId }, context);
            return new JoinOrPetitionClubResponse { mResult = JoinOrPetitionClubResult.CLUB_JOIN_SUCCESS };
        }
        if (settings.mPetitionAcceptance == RequestorAcceptance.CLUB_ACCEPT_NONE)
            throw Error(Blaze3RpcError.CLUBS_ERR_PETITION_DISABLED);
        await SendPetitionAsync(new SendPetitionRequest { mClubId = request.mClubId }, context);
        return new JoinOrPetitionClubResponse { mResult = JoinOrPetitionClubResult.CLUB_PETITION_SUCCESS };
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getPetitions)]
    public Task<GetPetitionsResponse> GetPetitionsAsync(GetPetitionsRequest request, BlazeRpcContext context)
    {
        var list = new List<ClubMessage>();
        if (Clubs.Enabled)
        {
            var me = Me(context);
            // A club's petitions are for its own members to see.
            var petitions = request.mPetitionsType == PetitionsType.CLUBS_PETITION_SENT_BY_ME
                ? Clubs.Messages("m.type = 1 AND m.sender_id = @u", ("u", Id(me)))
                : Clubs.MemberOf(Id(me))?.ClubId == request.mClubId
                    ? Clubs.Messages("m.type = 1 AND m.club_id = @c", ("c", (long)request.mClubId))
                    : new List<Clubs.Message>();
            list = petitions.Select(Clubs.ToBlaze).ToList();
        }
        return Task.FromResult(new GetPetitionsResponse { mClubPetitionsList = list });
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getPetitionsForClubs)]
    public Task<GetPetitionsForClubsResponse> GetPetitionsForClubsAsync(GetPetitionsForClubsRequest request, BlazeRpcContext context)
    {
        var map = new SortedDictionary<uint, List<ClubMessage>>();
        if (Clubs.Enabled)
        {
            // Only the caller's own club's petitions (GetPetitionsAsync).
            var mine = Clubs.MemberOf(Id(Me(context)))?.ClubId;
            foreach (var clubId in request.mClubIdList ?? new List<uint>())
                map[clubId] = clubId != mine ? new List<ClubMessage>() :
                    Clubs.Messages("m.type = 1 AND m.club_id = @c", ("c", (long)clubId)).Select(Clubs.ToBlaze).ToList();
        }
        return Task.FromResult(new GetPetitionsForClubsResponse { mClubPetitionListMap = map });
    }

    private static Clubs.Message Petition(uint id) =>
        Clubs.GetMessage(id) is { Type: MessageType.CLUBS_PETITION } m ? m : throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_ARGUMENT);

    [BlazeCommand((ushort)ClubsComponentCommand.acceptPetition)]
    public Task<NullStruct> AcceptPetitionAsync(ProcessPetitionRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var petition = Petition(request.mPetitionId);
        Membership(Me(context), petition.ClubId, MembershipStatus.CLUBS_GM);
        Clubs.DeleteMessage(petition.Id);
        if (Clubs.MemberOf(petition.SenderId) != null) throw Error(Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        CheckRoom(petition.ClubId);
        Clubs.AddMember(petition.ClubId, petition.SenderId, petition.SenderName);
        SessionClubChanged(petition.SenderId, petition.ClubId);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.declinePetition)]
    public Task<NullStruct> DeclinePetitionAsync(ProcessPetitionRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var petition = Petition(request.mPetitionId);
        Membership(Me(context), petition.ClubId, MembershipStatus.CLUBS_GM);
        Clubs.DeleteMessage(petition.Id);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.revokePetition)]
    public Task<NullStruct> RevokePetitionAsync(ProcessPetitionRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var petition = Petition(request.mPetitionId);
        if (petition.SenderId != Id(Me(context))) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        Clubs.DeleteMessage(petition.Id);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.sendInvitation)]
    public Task<NullStruct> SendInvitationAsync(SendInvitationRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        Membership(me, request.mClubId, MembershipStatus.CLUBS_GM);
        if (Clubs.MemberOf(request.mUserId) is { } current)
            throw Error(current.ClubId == request.mClubId ? Blaze3RpcError.CLUBS_ERR_ALREADY_MEMBER : Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        if (Clubs.Messages("m.type = 0 AND m.club_id = @c AND m.receiver_id = @u", ("c", (long)request.mClubId), ("u", request.mUserId)).Count > 0)
            throw Error(Blaze3RpcError.CLUBS_ERR_INVITATION_ALREADY_SENT);
        var name = Online(request.mUserId)?.UserIdentification.mName ?? "";
        Clubs.Send(MessageType.CLUBS_INVITATION, request.mClubId, Id(me), me.UserIdentification.mName, request.mUserId, name);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.getInvitations)]
    public Task<GetInvitationsResponse> GetInvitationsAsync(GetInvitationsRequest request, BlazeRpcContext context)
    {
        var list = new List<ClubMessage>();
        if (Clubs.Enabled)
        {
            var me = Me(context);
            var invitations = request.mInvitationsType switch
            {
                InvitationsType.CLUBS_SENT_BY_ME => Clubs.Messages("m.type = 0 AND m.sender_id = @u", ("u", Id(me))),
                InvitationsType.CLUBS_SENT_BY_CLUB => Clubs.Messages("m.type = 0 AND m.club_id = @c", ("c", (long)request.mClubId)),
                _ => Clubs.Messages("m.type = 0 AND m.receiver_id = @u", ("u", Id(me)))
            };
            list = invitations.Select(Clubs.ToBlaze).ToList();
        }
        return Task.FromResult(new GetInvitationsResponse { mClubInvList = list });
    }

    private static Clubs.Message Invitation(uint id) =>
        Clubs.GetMessage(id) is { Type: MessageType.CLUBS_INVITATION } m ? m : throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_ARGUMENT);

    [BlazeCommand((ushort)ClubsComponentCommand.acceptInvitation)]
    public Task<NullStruct> AcceptInvitationAsync(ProcessInvitationRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        var invitation = Invitation(request.mInvitationId);
        if (invitation.ReceiverId != Id(me)) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        if (Clubs.MemberOf(Id(me)) != null) throw Error(Blaze3RpcError.CLUBS_ERR_MAX_CLUBS);
        if (Clubs.Get(invitation.ClubId) == null)
        {
            Clubs.DeleteMessage(invitation.Id);
            throw Error(Blaze3RpcError.CLUBS_ERR_INVALID_CLUB_ID);
        }
        CheckRoom(invitation.ClubId);
        Clubs.DeleteMessage(invitation.Id);
        Clubs.AddMember(invitation.ClubId, Id(me), me.UserIdentification.mName);
        SetSessionClub(me, invitation.ClubId);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.declineInvitation)]
    public Task<NullStruct> DeclineInvitationAsync(ProcessInvitationRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var invitation = Invitation(request.mInvitationId);
        if (invitation.ReceiverId != Id(Me(context))) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        Clubs.DeleteMessage(invitation.Id);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.revokeInvitation)]
    public Task<NullStruct> RevokeInvitationAsync(ProcessInvitationRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var invitation = Invitation(request.mInvitationId);
        Membership(Me(context), invitation.ClubId, MembershipStatus.CLUBS_GM);
        Clubs.DeleteMessage(invitation.Id);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.countMessages)]
    public Task<CountMessagesResponse> CountMessagesAsync(CountMessagesRequest request, BlazeRpcContext context)
    {
        if (!Clubs.Enabled) return Task.FromResult(new CountMessagesResponse());
        var me = Me(context);
        var count = request.mMessageType == MessageType.CLUBS_PETITION
            ? Clubs.Messages("m.type = 1 AND m.club_id = @c", ("c", (long)request.mClubId)).Count
            : Clubs.Messages("m.type = 0 AND m.receiver_id = @u", ("u", Id(me))).Count;
        return Task.FromResult(new CountMessagesResponse { mCount = (uint)count });
    }

    // --- members and ranks ---

    [BlazeCommand((ushort)ClubsComponentCommand.removeMember)]
    public Task<NullStruct> RemoveMemberAsync(RemoveMemberRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        var mine = Membership(me, request.mClubId);
        var target = Clubs.MemberOf(request.mUserId);
        if (target == null || target.ClubId != request.mClubId) throw Error(Blaze3RpcError.CLUBS_ERR_USER_NOT_MEMBER);
        var members = Clubs.Members(request.mClubId);
        if (request.mUserId == Id(me))
        {
            // Leaving: the owner hands the club to a GM (or the longest member); the last one out disbands it.
            if (members.Count == 1)
            {
                Clubs.Disband(request.mClubId);
                SetSessionClub(me, 0);
                return Task.FromResult(new NullStruct());
            }
            if (mine.Status == MembershipStatus.CLUBS_OWNER)
            {
                var heir = members.Where(m => m.UserId != Id(me)).OrderByDescending(m => m.Status).ThenBy(m => m.Since).First();
                Clubs.SetStatus(request.mClubId, heir.UserId, MembershipStatus.CLUBS_OWNER);
            }
        }
        else
        {
            if (mine.Status < MembershipStatus.CLUBS_GM) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
            if (target.Status == MembershipStatus.CLUBS_OWNER) throw Error(Blaze3RpcError.CLUBS_ERR_CANNOT_KICK_OWNER);
            if (target.Status == MembershipStatus.CLUBS_GM && mine.Status != MembershipStatus.CLUBS_OWNER)
                throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        }
        Clubs.RemoveMember(request.mClubId, request.mUserId);
        SessionClubChanged(request.mUserId, 0);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.promoteToGM)]
    public Task<NullStruct> PromoteToGMAsync(PromoteToGMRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        var target = Clubs.MemberOf(request.mUserId);
        if (target == null || target.ClubId != request.mClubId) throw Error(Blaze3RpcError.CLUBS_ERR_USER_NOT_MEMBER);
        if (target.Status != MembershipStatus.CLUBS_MEMBER) throw Error(Blaze3RpcError.CLUBS_ERR_ALREADY_GM);
        if (Clubs.Members(request.mClubId).Count(m => m.Status > MembershipStatus.CLUBS_MEMBER) >= Clubs.MaxGms)
            throw Error(Blaze3RpcError.CLUBS_ERR_TOO_MANY_GMS);
        Clubs.SetStatus(request.mClubId, request.mUserId, MembershipStatus.CLUBS_GM);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.demoteToMember)]
    public Task<NullStruct> DemoteToMemberAsync(DemoteToMemberRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var mine = Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_GM);
        var target = Clubs.MemberOf(request.mUserId);
        if (target == null || target.ClubId != request.mClubId) throw Error(Blaze3RpcError.CLUBS_ERR_USER_NOT_MEMBER);
        if (target.Status == MembershipStatus.CLUBS_MEMBER) throw Error(Blaze3RpcError.CLUBS_ERR_DEMOTE_MEMBER);
        if (target.Status == MembershipStatus.CLUBS_OWNER) throw Error(Blaze3RpcError.CLUBS_ERR_DEMOTE_OWNER);
        if (mine.Status != MembershipStatus.CLUBS_OWNER && target.UserId != mine.UserId) throw Error(Blaze3RpcError.CLUBS_ERR_NO_PRIVILEGE);
        Clubs.SetStatus(request.mClubId, request.mUserId, MembershipStatus.CLUBS_MEMBER);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.transferOwnership)]
    public Task<NullStruct> TransferOwnershipAsync(TransferOwnershipRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        var me = Me(context);
        Membership(me, request.mClubId, MembershipStatus.CLUBS_OWNER);
        if (request.mUserId == Id(me)) throw Error(Blaze3RpcError.CLUBS_ERR_TRANSFER_OWNERSHIP_TO_OWNER);
        var target = Clubs.MemberOf(request.mUserId);
        if (target == null || target.ClubId != request.mClubId) throw Error(Blaze3RpcError.CLUBS_ERR_USER_NOT_MEMBER);
        Clubs.SetStatus(request.mClubId, request.mUserId, MembershipStatus.CLUBS_OWNER);
        Clubs.SetStatus(request.mClubId, Id(me),
            request.mExOwnersNewStatus == MembershipStatus.CLUBS_OWNER ? MembershipStatus.CLUBS_GM : request.mExOwnersNewStatus);
        return Task.FromResult(new NullStruct());
    }

    [BlazeCommand((ushort)ClubsComponentCommand.disbandClub)]
    public Task<NullStruct> DisbandClubAsync(DisbandClubRequest request, BlazeRpcContext context)
    {
        RequireDatabase();
        Membership(Me(context), request.mClubId, MembershipStatus.CLUBS_OWNER);
        var members = Clubs.Members(request.mClubId);
        Clubs.Disband(request.mClubId);
        foreach (var m in members) SessionClubChanged(m.UserId, 0);
        return Task.FromResult(new NullStruct());
    }

    // --- what clubs have but RinkSide keeps empty: news, records, awards, rivals, bans, ticker ---

    [BlazeCommand((ushort)ClubsComponentCommand.getNews)]
    public Task<GetNewsResponse> GetNewsAsync(GetNewsRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetNewsResponse { mLocalizedNewsList = new List<ClubLocalizedNews>(), mTotalPages = 0 });

    [BlazeCommand((ushort)ClubsComponentCommand.getNewsForClubs)]
    public Task<GetNewsForClubsResponse> GetNewsForClubsAsync(GetNewsForClubsRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetNewsForClubsResponse { mLocalizedNewsListMap = new SortedDictionary<uint, List<ClubLocalizedNews>>() });

    [BlazeCommand((ushort)ClubsComponentCommand.postNews)]
    public Task<NullStruct> PostNewsAsync(PostNewsRequest request, BlazeRpcContext context) => Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)ClubsComponentCommand.setNewsItemHidden)]
    public Task<NullStruct> SetNewsItemHiddenAsync(SetNewsItemHiddenRequest request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)ClubsComponentCommand.getClubRecordbook)]
    public Task<GetClubRecordbookResponse> GetClubRecordbookAsync(GetClubRecordbookRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetClubRecordbookResponse { mClubRecordList = new List<ClubRecord>() });

    [BlazeCommand((ushort)ClubsComponentCommand.resetClubRecords)]
    public Task<NullStruct> ResetClubRecordsAsync(ResetClubRecordsRequest request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)ClubsComponentCommand.getClubAwards)]
    public Task<GetClubAwardsResponse> GetClubAwardsAsync(GetClubAwardsRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetClubAwardsResponse { mClubAwardList = new List<ClubAward>() });

    [BlazeCommand((ushort)ClubsComponentCommand.listRivals)]
    public Task<ListRivalsResponse> ListRivalsAsync(ListRivalsRequest request, BlazeRpcContext context) =>
        Task.FromResult(new ListRivalsResponse { mClubRivalList = new List<ClubRival>() });

    [BlazeCommand((ushort)ClubsComponentCommand.getClubTickerMessages)]
    public Task<GetClubTickerMessagesResponse> GetClubTickerMessagesAsync(GetClubTickerMessagesRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetClubTickerMessagesResponse { mMsgList = new List<ClubTickerMessage>() });

    [BlazeCommand((ushort)ClubsComponentCommand.setClubTickerMessagesSubscription)]
    public Task<NullStruct> SetClubTickerMessagesSubscriptionAsync(SetClubTickerMessagesSubscriptionRequest request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());

    [BlazeCommand((ushort)ClubsComponentCommand.getClubBans)]
    public Task<GetClubBansResponse> GetClubBansAsync(GetClubBansRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetClubBansResponse { mUserIdToBanStatusMap = new SortedDictionary<long, uint>() });

    [BlazeCommand((ushort)ClubsComponentCommand.getUserBans)]
    public Task<GetUserBansResponse> GetUserBansAsync(GetUserBansRequest request, BlazeRpcContext context) =>
        Task.FromResult(new GetUserBansResponse { mClubIdToBanStatusMap = new SortedDictionary<uint, uint>() });

    [BlazeCommand((ushort)ClubsComponentCommand.banMember)]
    public Task<NullStruct> BanMemberAsync(BanUnbanMemberRequest request, BlazeRpcContext context) =>
        RemoveMemberAsync(new RemoveMemberRequest { mClubId = request.mClubId, mUserId = request.mUserId }, context);

    [BlazeCommand((ushort)ClubsComponentCommand.unbanMember)]
    public Task<NullStruct> UnbanMemberAsync(BanUnbanMemberRequest request, BlazeRpcContext context) =>
        Task.FromResult(new NullStruct());
}

public enum JoinOrPetitionClubResult
{
    CLUB_JOIN_AND_PETITION_FAILURE = 0,
    CLUB_JOIN_SUCCESS = 1,
    CLUB_PETITION_SUCCESS = 2,
}

[Tdf.TdfStruct]
public struct JoinOrPetitionClubRequest
{
    [Tdf.TdfMember("CLID")] public uint mClubId;
}

[Tdf.TdfStruct]
public struct JoinOrPetitionClubResponse
{
    [Tdf.TdfMember("CJPS")] public JoinOrPetitionClubResult mResult;
}
