using System;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using Blaze3SDK.Blaze;
using Blaze3SDK.Blaze.GameManager;
using Zamboni3;
using ZProtocol;
using Protocol = ZProtocol.ZProtocol;

// Pins what Blaze tells clients about a dedicated game when the relay provider has no free
// port (it answers NoCapacity): a dedicated topology with no server address, while Blaze
// itself treats the game as peer hosted. Runs the built blazeserver.dll against a stand-in
// provider on loopback.
internal static class NoPortTopologyTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    public static async Task Main()
    {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        int port = ((IPEndPoint)listener.LocalEndpoint).Port;
        ReserveRequest? asked = null;
        var provider = Task.Run(async () =>
        {
            using var client = await listener.AcceptTcpClientAsync();
            await using var stream = client.GetStream();
            asked = (await Protocol.ReadCommandAsync(stream) as ReserveInstanceCommand)?.Request;
            await Protocol.SendResponseAsync(stream, new GenericResponse { Status = Status.NoCapacity });
        });

        var program = typeof(ServerGame).Assembly.GetType("Zamboni3.Program")!;
        program.GetField("ZamboniConfig")!.SetValue(null, new ZamboniConfig
        {
            DatabaseConnectionString = "",
            StartLocalGameServerProvider = false,
            GameServerProviders = new() { ["test"] = new GameServerProviderConfig { Ip = "127.0.0.1", ZProtocolPort = (ushort)port } }
        });
        program.GetField("Database")!.SetValue(null, new Database());

        // Uninitialized: the constructor announces the player on a live connection.
        var creator = (ServerPlayer)RuntimeHelpers.GetUninitializedObject(typeof(ServerPlayer));
        creator.UserIdentification = new UserIdentification { mAccountId = 1, mBlazeId = 1, mName = "user_1" };
        creator.ExtendedData = new UserSessionExtendedData();
        var game = await ServerGame.CreateAsync(creator, new CreateGameRequest
        {
            mGameProtocolVersionString = "test",
            mSlotCapacities = new List<ushort> { 0, 2 },
        }, ZamboniTopology.Dedicated);
        await provider;
        listener.Stop();

        var data = game.ReplicatedGameData;
        var internalTopology = typeof(ServerGame).GetProperty("ZamboniTopology", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(game);
        Check(asked?.Topology == ZamboniTopology.Dedicated, "the provider was not asked for a dedicated instance");
        Check(data.mNetworkTopology == GameNetworkTopology.CLIENT_SERVER_DEDICATED, "clients were told " + data.mNetworkTopology);
        Check(data.mHostNetworkAddressList is { Count: 0 }, "clients were given a server address");
        Check(game.Instance is null, "Blaze kept a relay instance");
        Check(Equals(internalTopology, ZamboniTopology.PeerHosted), "Blaze's own topology is " + internalTopology);
        Check(data.mGameState == GameState.INITIALIZING, "game state " + data.mGameState);
        Check(data.mTopologyHostInfo.mPlayerId == 1 && data.mTopologyHostInfo.mSlotId == 1, "topology host is not the creator in slot 1");
        Console.WriteLine($"No free port: clients see {data.mNetworkTopology}, {data.mHostNetworkAddressList.Count} host addresses, " +
                          $"state {data.mGameState}, topology host {data.mTopologyHostInfo.mPlayerId} slot {data.mTopologyHostInfo.mSlotId}; Blaze uses {internalTopology}");
    }
}
