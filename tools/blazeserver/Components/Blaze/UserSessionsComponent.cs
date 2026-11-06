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
    // (src/online/online.cpp, XNetXnAddrToInAddr).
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

    public override Task<UserData> LookupUserAsync(UserIdentification request, BlazeRpcContext context)
    {
        var found = !string.IsNullOrEmpty(request.mName) ? Online(ServerManager.GetServerPlayerByName(request.mName))
            : request.mBlazeId != 0 ? ById(request.mBlazeId) : null;
        if (found == null) throw new BlazeRpcException(Blaze3RpcError.USER_ERR_USER_NOT_FOUND);
        return Task.FromResult(found.Value);
    }

    // Users the game names by id: GM Connected's league members are their XUIDs (= blaze ids,
    // tools/matchserver/gmconnected.py), and the game shows a commissioner's or a team's GMs by
    // looking them up (Select Team waits for the answer). One who is not online is answered with
    // the name he last signed in with since the server started.
    private static readonly System.Collections.Concurrent.ConcurrentDictionary<long, UserIdentification> Known = new();

    public static void Remember(UserIdentification user) => Known[user.mBlazeId] = user;

    private static UserData? Online(ServerPlayer player) => player == null ? null : new UserData
    {
        mExtendedData = player.ExtendedData,
        mStatusFlags = UserDataFlags.Online,
        mUserInfo = player.UserIdentification
    };

    private static UserData? ById(long id)
    {
        var online = Online(ServerManager.GetServerPlayerByUserId(id) ??
                            ServerManager.GetServerPlayers().Values.FirstOrDefault(p => p.UserIdentification.mBlazeId == id));
        if (online != null) return online;
        return Known.TryGetValue(id, out var user) ? new UserData { mUserInfo = user } : null;
    }

    public override Task<UserDataResponse> LookupUsersAsync(LookupUsersRequest request, BlazeRpcContext context)
    {
        var response = new UserDataResponse();
        response.mUserDataList = new List<UserData>();

        foreach (var user in request.mUserIdentificationList)
        {
            var found = request.mLookupType switch
            {
                LookupUsersRequest.LookupType.PERSONA_NAME => Online(ServerManager.GetServerPlayerByName(user.mName)),
                LookupUsersRequest.LookupType.BLAZE_ID => ById(user.mBlazeId),
                LookupUsersRequest.LookupType.EXTERNAL_ID => ById((long)(user.mExternalId & 0x7FFFFFFFFFFFFFFF)),
                _ => null
            };
            if (found != null) response.mUserDataList.Add(found.Value);
        }

        return Task.FromResult(response);
    }
}