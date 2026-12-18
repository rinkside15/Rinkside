using ZamboniDedicated;
using ZProtocol;

namespace ZamboniGameServerProvider;

internal sealed class DedicatedInstance : GameInstance
{
    private Dedicated? Dedicated { get; set; }
    private int MaxPlayers { get; }

    public DedicatedInstance(ushort port, ReserveRequest request, string matchmakerIpAddress)
    {
        GameId = request.GameId;
        Guid = request.Guid;
        Topology = request.Topology;
        GameProtocolVersion = request.GameProtocolVersion;
        Port = port;
        MaxPlayers = request.MaxPlayers;
        MatchmakerIpAddress = matchmakerIpAddress;
        MatchmakerZProtocolPort = request.MatchMakerZProtocolPort;
    }

    public override void Start()
    {
        Dedicated = new Dedicated(ticksPerSecond: 30, maxClients: MaxPlayers, port: Port, standalone: false, gameId: GameId);
        Dedicated.Start();
        Dedicated.PlayerLeavingAction += InformPlayerLeaving;
        Dedicated.PlayStarted += InformPlayStarted;
    }

    private void InformPlayStarted() => GameServerProvider.RaisePlayStarted(Guid);

    public override void Stop()
    {
        // Null when Start failed (the port could not be bound); the reserve still cleans up.
        if (Dedicated == null) return;
        Dedicated.Stop();
        Dedicated.PlayerLeavingAction -= InformPlayerLeaving;
        Dedicated.PlayStarted -= InformPlayStarted;
    }

    public override bool AddJoiningPlayer(byte slot, string ipAddress)
    {
        return Dedicated != null && Dedicated.AddJoiningPlayer(slot, ipAddress);
    }

    public override async void InformPlayerLeaving(byte slot)
    {
        await GameServerProvider.SendAsync(MatchmakerIpAddress, MatchmakerZProtocolPort, new PlayerLeavingCommand(slot, Guid));
    }
}