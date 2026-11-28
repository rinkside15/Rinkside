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
    // Since the last stats line: inputs that replaced a pending Supersedable one.
    public int Folds { get; set; }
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
    // Catch-up rounds this player may still cause (Dedicated.BuildAndSendCatchUpTick).
    public double CatchUpCredit { get; set; }

    // A player is never sent their own inputs: each tick tells them how many of theirs were
    // used (RecipientInputsConsumedSinceLastTick), and their game takes that many off the
    // front of its own list, the last one being its input for the tick. A newer input
    // replaces a pending Supersedable one, so each pending entry counts the inputs it stands
    // for, and they are counted on the tick the entry is used. (Counting a replaced input when
    // it was replaced, with a Guaranteed one still in front, had the player's game apply a
    // different input for its own skater than everyone else's did: its copy drifted, and the
    // sync vote dropped it.)
    private List<byte> PendingWeights { get; } = new();

    public void EnqueueInput(PlayerInputSubPacket input)
    {
        HasEverSentInput = true;
        InputsReceived++;
        if (PendingInputs.Count > 0 && PendingInputs[^1].InputKind == InputPayloadKind.Supersedable &&
            PendingWeights[^1] < byte.MaxValue)
        {
            PendingInputs[^1] = input;
            PendingWeights[^1]++;
            Folds++;
        }
        else
        {
            PendingInputs.Add(input);
            PendingWeights.Add(1);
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
        InputsConsumedSinceLastTick = (byte)Math.Min(byte.MaxValue, InputsConsumedSinceLastTick + PendingWeights[0]);
        PendingInputs.RemoveAt(0);
        PendingWeights.RemoveAt(0);
        return input;
    }

    public override string ToString()
    {
        return $"[[{PlayerIdentifier}][{IpEndpoint}][slot {Slot}]]";
    }
}