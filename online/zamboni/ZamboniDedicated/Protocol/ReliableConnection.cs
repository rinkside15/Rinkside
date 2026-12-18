using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using NLog;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;

namespace ZamboniDedicated.Protocol;

public class ReliableConnection
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    private Stopwatch Clock { get; }
    private List<Packet> SentUnacknowledgedPackets { get; } = new();
    private List<long> SentUnacknowledgedAtMs { get; } = new();
    private UdpClient ServerUdpClient { get; }
    private IPEndPoint Destination { get; }
    private bool HasAcceptedAnyPacket { get; set; }
    private int SentSinceLastSync { get; set; }

    public long LastSyncSentMs { get; private set; }
    public uint LastEcho { get; set; }
    public long LastEchoReceivedTick { get; set; }

    private uint CurrentOutgoingSequence { get; set; } = 256;
    private uint NextExpectedIncomingSequence { get; set; } = 256;
    public static uint SequenceMax => 16777215;

    public long LastAnySendMs { get; private set; }
    // The sequence our next packet gets, and the highest one they acknowledged (their game
    // acknowledges only while it runs the match: one still loading sends but doesn't ack).
    public uint NextOutgoingSequence => CurrentOutgoingSequence;
    public uint HighestAcknowledged { get; private set; }
    public int UnacknowledgedCount => SentUnacknowledgedPackets.Count;
    // How long the oldest packet they haven't confirmed has been waiting (0 = none).
    public long OldestUnacknowledgedAgeMs =>
        SentUnacknowledgedAtMs.Count == 0 ? 0 : Clock.ElapsedMilliseconds - SentUnacknowledgedAtMs[0];
    public long LastReceiveMs { get; set; }

    public ReliableConnection(UdpClient serverUdpClient, IPEndPoint destination, Stopwatch clock)
    {
        ServerUdpClient = serverUdpClient;
        Destination = destination;
        Clock = clock;
    }

    public void Send(IReadOnlyList<ISubPacket> subPackets)
    {
        uint ack = ComputeAck();
        var header = new PacketHeader(0, 0, CurrentOutgoingSequence, ack);
        var packet = new Packet { Header = header, SubPackets = subPackets };

        // A lossy connection gets every packet twice, the second copy with the next one: a
        // single lost packet then costs nothing instead of a round trip of stalled play
        // (the game drops everything after a gap until the missing packet arrives).
        if ((AlwaysRedundant || Clock.ElapsedMilliseconds < RedundantUntilMs) && SentUnacknowledgedPackets.Count > 0 &&
            SentUnacknowledgedPackets[^1].Header.SequenceNumber == CurrentOutgoingSequence - 1)
        {
            Transmit(SentUnacknowledgedPackets[^1], true);
            Redundant++;
        }
        Transmit(packet, false);
        SentUnacknowledgedPackets.Add(packet);
        SentUnacknowledgedAtMs.Add(Clock.ElapsedMilliseconds);
        LastTransmitMs.Add(Clock.ElapsedMilliseconds);
        CurrentOutgoingSequence++;
        SentSinceLastSync++;
    }

    private uint ComputeAck()
    {
        return HasAcceptedAnyPacket ? NextExpectedIncomingSequence - 1 : SequenceMax;
    }

    // Since the last stats line (Dedicated.LogConnectionStats).
    public int ResendRequests { get; private set; }
    public int PacketsSent { get; private set; }
    public int Retransmits { get; private set; }
    public int ResendRequestsSent { get; private set; }
    public int IncomingAccepted { get; private set; }
    public int IncomingOld { get; private set; }
    public int IncomingAhead { get; private set; }
    public int Redundant { get; private set; }

    public void ResetStats() =>
        ResendRequests = PacketsSent = Retransmits = ResendRequestsSent = IncomingAccepted = IncomingOld = IncomingAhead = Redundant = 0;

    // Resends are go-back-N bursts with a ceiling: a resend request for a sequence resends
    // it and at most RetransmitBurst packets after it, and requests that burst covers are
    // ignored for RetransmitRequestIntervalMs (the game asks again for every packet that
    // arrives after a gap: up to thousands of requests a second from a lagging player). A
    // packet left unacknowledged for RetransmitTimeoutMs starts a burst on its own (a lost
    // request). Before, every request resent the whole backlog, and the flood of resends
    // made a lagging player fall further and further behind.
    private const int RetransmitBurst = 24;
    private const int RetransmitRequestIntervalMs = 150;
    private const int RetransmitTimeoutMs = 300;
    private const int RequestResendMinIntervalMs = 50;
    private List<long> LastTransmitMs { get; } = new();
    private long LastResendRequestSentMs { get; set; } = -RequestResendMinIntervalMs;
    private uint _lastBurstFrom;
    private long _lastBurstMs = long.MinValue / 2;

    // They are missing missingSequence (and, go-back-N, dropped what came after it).
    public void RetransmitFrom(uint missingSequence)
    {
        ResendRequests++;
        long now = Clock.ElapsedMilliseconds;
        // A request the last burst already covers (or an older, delayed one) waits.
        if (now - _lastBurstMs < ResendTimerMs(RetransmitRequestIntervalMs) && missingSequence < _lastBurstFrom + RetransmitBurst) return;
        RetransmitBurstFrom(missingSequence, now);
    }

    // Every tick: a burst from the oldest packet once it has waited too long.
    public void RetransmitOverdue()
    {
        if (SentUnacknowledgedPackets.Count == 0) return;
        long now = Clock.ElapsedMilliseconds;
        if (now - LastTransmitMs[0] < ResendTimerMs(RetransmitTimeoutMs)) return;
        RetransmitBurstFrom(SentUnacknowledgedPackets[0].Header.SequenceNumber, now);
    }

    // How long a connection keeps getting duplicate packets after its last resend.
    private const int RedundantForMs = 5000;
    private long RedundantUntilMs { get; set; }
    // NHL_DEDICATED_DUPLICATE=1: every connection always gets every packet twice (experiment L3 first).
    private static readonly bool AlwaysRedundant = Environment.GetEnvironmentVariable("NHL_DEDICATED_DUPLICATE") == "1";

    // NHL_DEDICATED_RTT_RESEND=1: both resend timers follow the connection's measured round
    // trip (RttEstimator) instead of the fixed 150/300 ms.
    private static readonly bool RttResend = Environment.GetEnvironmentVariable("NHL_DEDICATED_RTT_RESEND") == "1";
    private readonly RttEstimator _rtt = new();
    private long _firstSyncSentMs = -1;

    private int ResendTimerMs(int fixedMs) => RttResend ? _rtt.TimeoutMs(fixedMs) : fixedMs;

    // Their sync block reflects the timestamp of our last sync plus how long they held it, so
    // now minus it is the round trip. One outside what we have sent is from before they heard
    // our first sync.
    public void OnSyncReceived(uint reflectedTimestamp, long now)
    {
        if (_firstSyncSentMs < 0 || reflectedTimestamp < _firstSyncSentMs || reflectedTimestamp > now) return;
        _rtt.Add((int)(now - reflectedTimestamp));
    }

    private void RetransmitBurstFrom(uint fromSequence, long now)
    {
        RedundantUntilMs = now + RedundantForMs;
        int sent = 0;
        for (int i = 0; i < SentUnacknowledgedPackets.Count && sent < RetransmitBurst; i++)
        {
            if (SentUnacknowledgedPackets[i].Header.SequenceNumber < fromSequence) continue;
            Transmit(SentUnacknowledgedPackets[i], true);
            LastTransmitMs[i] = now;
            Retransmits++;
            sent++;
        }
        _lastBurstFrom = fromSequence;
        _lastBurstMs = now;
    }

    // Ask them to resend from missingSequence, at most once per RequestResendMinIntervalMs.
    public void RequestResend(uint missingSequence)
    {
        long now = Clock.ElapsedMilliseconds;
        if (now - LastResendRequestSentMs < RequestResendMinIntervalMs) return;
        LastResendRequestSentMs = now;
        ResendRequestsSent++;
        SendSignalPacket(new ResendRequest(missingSequence));
    }

    private void Transmit(Packet packet, bool retransmission)
    {
        byte[] bytes = PacketEncoder.Encode(packet);

        LastAnySendMs = Clock.ElapsedMilliseconds;
        PacketsSent++;
        SendRaw(bytes);
        // NLog builds the message, a hex dump of the packet, even with Trace off.
        if (Logger.IsTraceEnabled) Logger.Trace($"Sending to: {Destination.Address} retransmission: {retransmission} {packet}");
    }

    private void SendRaw(byte[] bytes)
    {
        if (LagSim.Instance is { } lagSim)
            lagSim.Pass(Destination, false, () => SendNow(bytes));
        else
            SendNow(bytes);
    }

    // A send the OS refuses (no route for a moment, a destination such as port 0) loses this
    // datagram as the network would: resends or the stall kick deal with it. Thrown, it ended the
    // tick thread and, relays being in the Blaze process, the whole server.
    private void SendNow(byte[] bytes)
    {
        try
        {
            ServerUdpClient.Send(bytes, bytes.Length, Destination);
        }
        catch (SocketException ex)
        {
            if (Logger.IsDebugEnabled) Logger.Debug($"Send to {Destination} failed: {ex.SocketErrorCode}");
        }
    }

    public void AcknowledgeUpTo(uint ackValue)
    {
        if (ackValue >= SequenceMax)
        {
            return;
        }
        if (ackValue > HighestAcknowledged) HighestAcknowledged = ackValue;

        while (SentUnacknowledgedPackets.Count > 0 && SentUnacknowledgedPackets[0].Header.SequenceNumber <= ackValue)
        {
            SentUnacknowledgedPackets.RemoveAt(0);
            SentUnacknowledgedAtMs.RemoveAt(0);
            LastTransmitMs.RemoveAt(0);
        }
    }

    public bool TryAcceptIncoming(uint incomingSeq, out uint missingSeq)
    {
        missingSeq = 0;
        if (incomingSeq == NextExpectedIncomingSequence)
        {
            NextExpectedIncomingSequence++;
            HasAcceptedAnyPacket = true;
            IncomingAccepted++;
            return true;
        }

        if (incomingSeq > NextExpectedIncomingSequence)
        {
            missingSeq = NextExpectedIncomingSequence;
            IncomingAhead++;
        }
        else
        {
            IncomingOld++;
        }

        return false;
    }

    public void SendSignalPacket(ISignalPacket signalPacket)
    {
        var packet = signalPacket.ToPacket();
        SendRaw(PacketEncoder.Encode(packet));
        if (Logger.IsTraceEnabled) Logger.Trace("Sending to: " + Destination.Address + " " + packet);
    }

    public void BuildAndSendSyncPing()
    {
        var now = Clock.ElapsedMilliseconds;
        uint reflectedTimestamp = LastEcho + (uint)(now - LastEchoReceivedTick);
        uint localTimestamp = (uint)now;
        if (_firstSyncSentMs < 0) _firstSyncSentMs = now;
        byte psls = TakeSentSinceLastSync();

        var sync = new SyncSubPacket { Sync = new SyncBlock(reflectedTimestamp, localTimestamp, ReportedLatencyMs: 0, PacketsSinceLastSync: psls) };
        Send([sync]);
        LastSyncSentMs = now;
    }

    private byte TakeSentSinceLastSync()
    {
        int n = Math.Min(255, SentSinceLastSync);
        SentSinceLastSync = 0;
        return (byte)n;
    }
}