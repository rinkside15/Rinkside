using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets.SubPackets;

namespace ZamboniDedicated;

public class Player
{
    private uint PlayerIdentifier { get; }
    public IPEndPoint IpEndpoint { get; }
    public ReliableConnection ReliableConnection { get; }
    public bool Ready { get; set; }
    private List<PlayerInputSubPacket> PendingInputs { get; } = new();
    public bool HasEverSentInput { get; private set; }
    public bool HasPendingInput => PendingInputs.Count > 0;
    public int PendingInputCount => PendingInputs.Count;
    // Ticks since the last stats line where this player had no input to give.
    public int StarvedTicks { get; set; }
    public byte Slot { get; init; }
    public byte InputsConsumedSinceLastTick { get; private set; }

    public Player(uint playerIdentifier, IPEndPoint endpoint, UdpClient serverUdpClient, Stopwatch clock)
    {
        PlayerIdentifier = playerIdentifier;
        ReliableConnection = new ReliableConnection(serverUdpClient, endpoint, clock);
        IpEndpoint = endpoint;
    }

    public void ResetConsumedCount() => InputsConsumedSinceLastTick = 0;

    public int InputsReceived { get; set; }
    // When this player started lagging (-1: not lagging); Dedicated.CheckLaggingPlayers.
    public long LagSinceMs { get; set; } = -1;
    // Silences during the match (Dedicated.CheckLaggingPlayers): the current one, and when
    // the recent dropouts happened.
    public bool SilenceLogged { get; set; }
    public bool DropoutCounted { get; set; }
    public long LongestSilenceMs { get; set; }
    public List<long> DropoutsMs { get; } = new();
    // The match (Dedicated.CheckLaggingPlayers): the first packet sent to them after it
    // started, and when their game first acknowledged one (-1: still loading).
    public uint MatchStartSequence { get; set; }
    public long InMatchSinceMs { get; set; } = -1;
    public long JoinedMs { get; init; }

    public void EnqueueInput(PlayerInputSubPacket input)
    {
        HasEverSentInput = true;
        InputsReceived++;
        if (PendingInputs.Count > 0 && PendingInputs[^1].InputKind == InputPayloadKind.Supersedable)
        {
            PendingInputs[^1] = input;
            InputsConsumedSinceLastTick++;
        }
        else
        {
            PendingInputs.Add(input);
        }
    }

    public PlayerInputSubPacket TakeInputForTick()
    {
        if (PendingInputs.Count == 0)
        {
            StarvedTicks++;
            return new PlayerInputSubPacket(InputPayloadKind.Empty, Array.Empty<byte>());
        }

        var input = PendingInputs[0];
        PendingInputs.RemoveAt(0);
        InputsConsumedSinceLastTick++;
        return input;
    }

    public override string ToString()
    {
        return $"[[{PlayerIdentifier}][{IpEndpoint}][slot {Slot}]]";
    }
}