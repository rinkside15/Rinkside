using System.Net;
using System.Net.Sockets;
using Blaze3SDK;
using Blaze3SDK.Blaze;
using Blaze3SDK.Components;
using BlazeCommon;

namespace Zamboni3.Components.Blaze;

internal class UserSessionsComponent : UserSessionsBase.Server
{
    public override Task<NullStruct> UpdateNetworkInfoAsync(NetworkInfo request, BlazeRpcContext context)
    {
        var serverPlayer = ServerManager.GetServerPlayerByConnectionId(context.Connection.ID);
        if (serverPlayer == null) return Task.FromResult(new NullStruct());

        UserSessionExtendedData serverPlayerExtendedData;
        lock (serverPlayer)  // as ServerManager.SetUserGame, which writes the same data
        {
            serverPlayerExtendedData = serverPlayer.ExtendedData;
            SetPublicAddress(request.mAddress, context);
            serverPlayerExtendedData.mAddress = request.mAddress;
            serverPlayerExtendedData.mQosData = request.mQosData;
            serverPlayerExtendedData.mBestPingSiteAlias = request.mPingSiteLatencyByAliasMap.MinBy(pair => pair.Value).Key;
            serverPlayer.ExtendedData = serverPlayerExtendedData;
        }

        NotifyUserSessionExtendedDataUpdateAsync(context.BlazeConnection, new UserSessionExtendedDataUpdate
        {
            mExtendedData = serverPlayerExtendedData,
            mUserId = serverPlayer.UserIdentification.mBlazeId
        }, true);

        return Task.FromResult(new NullStruct());
    }

    // The game's XNADDR (XboxClientAddress.XDDR) holds its LAN address twice:
    // ina at 0 and inaOnline at 4. Peers on other networks need the public
    // one, which only the server sees, so inaOnline becomes the address this
    // connection comes from; the game uses ina for peers on its own subnet
    // (online/client/network/online.cpp, XNetXnAddrToInAddr).
    private static void SetPublicAddress(NetworkAddress address, BlazeRpcContext context)
    {
        if (address?.XboxClientAddress is not { mXnAddr: { Length: >= 8 } xnAddr }) return;
        if (context.Connection.Socket.RemoteEndPoint is not IPEndPoint remote) return;
        var ip = remote.Address.IsIPv4MappedToIPv6 ? remote.Address.MapToIPv4() : remote.Address;
        if (ip.AddressFamily != AddressFamily.InterNetwork || IsPrivate(ip)) return;
        ip.GetAddressBytes().CopyTo(xnAddr, 4);
    }

    private static bool IsPrivate(IPAddress ip)
    {
        var b = ip.GetAddressBytes();
        return b[0] == 10 || b[0] == 127 || (b[0] == 172 && b[1] >= 16 && b[1] < 32) ||
               (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254) || (b[0] == 100 && b[1] >= 64 && b[1] < 128);
    }

    // public override Task<NullStruct> UpdateExtendedDataAttributeAsync(NullStruct request, BlazeRpcContext context)
    // {
    //     //This was fired only once?
    //     return Task.FromResult(new NullStruct());
    // }

    public override Task<NullStruct> UpdateHardwareFlagsAsync(UpdateHardwareFlagsRequest request, BlazeRpcContext context)
    {
        return Task.FromResult(new NullStruct());
    }

    public override async Task<UserData> LookupUserAsync(UserIdentification request, BlazeRpcContext context)
    {
        var me = SignedIn(context);
        var found = !string.IsNullOrEmpty(request.mName) ? Online(ServerManager.GetServerPlayerByName(request.mName), me)
            : request.mBlazeId != 0 ? await ById(request.mBlazeId, me) : null;
        if (found == null) throw new BlazeRpcException(Blaze3RpcError.USER_ERR_USER_NOT_FOUND);
        return found.Value;
    }

    // Users the game names by id: GM Connected's league members are their XUIDs (= blaze ids,
    // online/matchserver/gmconnected.py), and the game shows a commissioner's or a team's GMs by
    // looking them up (Select Team and the league hub wait for the answer; one id left out of
    // the reply shows "server not available"). One who is not online is answered by KnownUsers:
    // the name they last signed in with, or their match server account's.
    public static void Remember(UserIdentification user) => KnownUsers.Remember(user);

    // Lookups answer signed-in players only: they used to map gamertags to public addresses and
    // games for anyone, and each unknown id costs a database query and a match server request.
    private static ServerPlayer SignedIn(BlazeRpcContext context) =>
        ServerManager.GetServerPlayerByConnectionId(context.Connection.ID) ??
        throw new BlazeRpcException(Blaze3RpcError.ERR_AUTHENTICATION_REQUIRED);

    // Another player's address (its public one, SetPublicAddress) is left out: a peer-hosted game
    // gives its members each other's addresses in the game's own roster.
    private static UserData? Online(ServerPlayer player, ServerPlayer asker)
    {
        if (player == null) return null;
        var data = player.ExtendedData;
        if (!ReferenceEquals(player, asker)) data.mAddress = null;
        return new UserData { mExtendedData = data, mStatusFlags = UserDataFlags.Online, mUserInfo = player.UserIdentification };
    }

    private static async Task<UserData?> ById(long id, ServerPlayer asker)
    {
        var online = Online(ServerManager.GetServerPlayerByUserId(id) ??
                            ServerManager.GetServerPlayers().Values.FirstOrDefault(p => p.UserIdentification.mBlazeId == id), asker);
        if (online != null) return online;
        return await KnownUsers.FindAsync(id) is { } user ? new UserData { mUserInfo = user } : null;
    }

    // Ids per lookupUsers: a GM Connected league's members are far fewer (30 teams, a few GMs each).
    private const int MaxLookup = 256;

    public override async Task<UserDataResponse> LookupUsersAsync(LookupUsersRequest request, BlazeRpcContext context)
    {
        var me = SignedIn(context);
        var response = new UserDataResponse();
        response.mUserDataList = new List<UserData>();

        foreach (var user in (request.mUserIdentificationList ?? new List<UserIdentification>()).Take(MaxLookup))
        {
            var found = request.mLookupType switch
            {
                LookupUsersRequest.LookupType.PERSONA_NAME => Online(ServerManager.GetServerPlayerByName(user.mName), me),
                LookupUsersRequest.LookupType.BLAZE_ID => await ById(user.mBlazeId, me),
                LookupUsersRequest.LookupType.EXTERNAL_ID => await ById((long)(user.mExternalId & 0x7FFFFFFFFFFFFFFF), me),
                _ => null
            };
            if (found != null) response.mUserDataList.Add(found.Value);
        }

        return response;
    }
}