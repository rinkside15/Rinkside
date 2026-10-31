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
        var target = ServerManager.GetServerPlayerByName(request.mName);
        if (target == null) throw new BlazeRpcException(Blaze3RpcError.USER_ERR_USER_NOT_FOUND);
        return Task.FromResult(new UserData
        {
            mExtendedData = target.ExtendedData,
            mStatusFlags = UserDataFlags.Online,
            mUserInfo = target.UserIdentification
        });
    }

    public override Task<UserDataResponse> LookupUsersAsync(LookupUsersRequest request, BlazeRpcContext context)
    {
        var response = new UserDataResponse();
        response.mUserDataList = new List<UserData>();

        if (request.mLookupType.Equals(LookupUsersRequest.LookupType.PERSONA_NAME))
            foreach (var variable in request.mUserIdentificationList)
            {
                var serverPlayer = ServerManager.GetServerPlayerByName(variable.mName);
                if (serverPlayer != null)
                    response.mUserDataList.Add(new UserData
                    {
                        mExtendedData = serverPlayer.ExtendedData,
                        mStatusFlags = UserDataFlags.Online,
                        mUserInfo = serverPlayer.UserIdentification
                    });
            }

        return Task.FromResult(response);
    }
}