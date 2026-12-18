using System.Net;
using Blaze3SDK.Blaze.Redirector;
using Blaze3SDK.Components;
using BlazeCommon;

namespace Zamboni3.Components.Blaze;

internal class RedirectorComponent : RedirectorComponentBase.Server
{
    public override Task<ServerInstanceInfo> GetServerInstanceAsync(ServerInstanceRequest request, BlazeRpcContext context)
    {
        var target = Slots.RedirectTarget(Program.ZamboniConfig.RedirectTargetFile);
        var host = target?.Ip ?? CoreServerHost(context);
        var responseData = new ServerInstanceInfo
        {
            mAddress = new ServerAddress
            {
                IpAddress = new IpAddress
                {
                    mHostname = host,
                    mIp = Util.GetIPAddressAsUInt(host),
                    mPort = target?.Port ?? Program.ZamboniConfig.CoreServerPort
                }
            },
            mSecure = false,
            mDefaultDnsAddress = 0
        };

        return Task.FromResult(responseData);
    }

    // The core server lives on this machine, so a player on it or on its LAN gets the
    // address they reached the redirector at (127.0.0.1, 192.168.x.y): a server on a
    // home PC then needs no router "loopback" for its own player. Players from the
    // internet get the public address (CoreServerIp).
    private static string CoreServerHost(BlazeRpcContext context)
    {
        // Test rigs: NHL_TEST_CORE_HOST sends every game to that address (a delaying proxy).
        if (Environment.GetEnvironmentVariable("NHL_TEST_CORE_HOST") is { Length: > 0 } forced) return forced;
        var socket = context.Connection.Socket;
        if (socket.RemoteEndPoint is IPEndPoint remote && socket.LocalEndPoint is IPEndPoint local)
        {
            var ip = remote.Address.IsIPv4MappedToIPv6 ? remote.Address.MapToIPv4() : remote.Address;
            var b = ip.GetAddressBytes();
            var nearby = IPAddress.IsLoopback(ip) || b[0] == 10 || (b[0] == 172 && b[1] >= 16 && b[1] < 32) ||
                         (b[0] == 192 && b[1] == 168);
            if (nearby && b.Length == 4)
            {
                var here = local.Address.IsIPv4MappedToIPv6 ? local.Address.MapToIPv4() : local.Address;
                return here.ToString();
            }
        }
        return Program.GameServerIp;
    }
}
