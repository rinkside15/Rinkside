using System.Buffers.Binary;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;

namespace ZamboniSynth;

// One fake game on a relay: connects, waits for the full roster, says Ready, then sends an
// input every Step (30 Hz). Like the game, it takes the relay's packets strictly in order and
// asks for a resend on every packet that arrives after a gap.
public sealed class SynthClient
{
    private const int RetransmitBurst = 24;
    private const int SignalEveryMs = 200;
    private const int RecordEvery = 5;
    private const int RecordSize = 12;

    public int Match { get; }
    public int Slot { get; }
    public int LocalPort { get; }
    private readonly int _players;
    private readonly bool _desync;
    private readonly UdpClient _udp;
    private readonly Stopwatch _clock;
    private readonly Random _random;
    private readonly object _lock = new();
    private readonly List<(uint Seq, byte[] Bytes)> _unacked = new();
    private uint _nextSeq = 256;
    private uint _expected = 256;
    private bool _acceptedAny;
    private long _lastSignalMs = -SignalEveryMs;
    private int _rosterCount;
    private bool _readySent;
    private int _inputs;
    private readonly byte[] _sticks = new byte[5];
    private long _lastTickTicks = -1;
    private volatile bool _closing;

    public bool Connected { get; private set; }
    public bool MatchStarted { get; private set; }
    public List<double> TickIntervalsMs { get; } = new();
    public int Ticks { get; private set; }
    public int ResendRequestsSent { get; private set; }
    public int ResendRequestsReceived { get; private set; }
    public int Retransmits { get; private set; }
    public int Duplicates { get; private set; }
    // Set to a list to keep every CombinedInputs payload (tests: tools/tests/test_observer_relay.cs).
    public List<byte[]>? CombinedLog { get; set; }
    public int RosterUpdates { get; private set; }

    public SynthClient(int match, int slot, int players, IPEndPoint relay, int localPort, Stopwatch clock, bool desync)
    {
        Match = match;
        Slot = slot;
        LocalPort = localPort;
        _players = players;
        _desync = desync;
        _clock = clock;
        _random = new Random(match * 100 + slot);
        _udp = new UdpClient(new IPEndPoint(IPAddress.Any, localPort));
        _udp.Connect(relay);
        new Thread(ReceiveLoop) { IsBackground = true, Name = $"synth {match}/{slot}" }.Start();
    }

    // Called by the sender thread every tick period.
    public void Step()
    {
        long now = _clock.ElapsedMilliseconds;
        lock (_lock)
        {
            if (!Connected)
            {
                if (now - _lastSignalMs < SignalEveryMs) return;
                _lastSignalMs = now;
                SendRaw(PacketEncoder.Encode(new ConnectPacket((uint)LocalPort).ToPacket()));
            }
            else if (!_readySent && _rosterCount >= _players)
            {
                _readySent = true;
                Send(new ReadinessSubPacket(true));
            }
            else if (MatchStarted)
            {
                Send(NextInput());
            }
            else if (now - _lastSignalMs >= SignalEveryMs)
            {
                // Before the match: acknowledges what the relay sent and keeps us from being stalled out.
                _lastSignalMs = now;
                Send(new SyncSubPacket { Sync = new SyncBlock(0, (uint)now, 0, 0) });
            }
        }
    }

    public void Close()
    {
        _closing = true;
        lock (_lock)
        {
            if (Connected) SendRaw(PacketEncoder.Encode(new DisconnectPacket((uint)LocalPort).ToPacket()));
        }
        _udp.Close();
    }

    // Plausible pad input (online/client; digest-1b I10): a small header, a few stick bytes that
    // wander, and every RecordEvery-th input a Guaranteed one carrying a sync record (bit 0x80
    // in byte 2, then tag, flag, two unused bytes, state and game time, big-endian), which is
    // what the relay's SyncVote reads. Every copy of a match records the same state for the
    // same game time unless this one is told to drift.
    private PlayerInputSubPacket NextInput()
    {
        int n = _inputs++;
        for (int i = 0; i < _sticks.Length; i++) _sticks[i] = (byte)(_sticks[i] + _random.Next(-3, 4));
        bool record = n % RecordEvery == RecordEvery - 1;
        var payload = new byte[5 + _sticks.Length + (record ? RecordSize : 0)];
        payload[0] = (byte)payload.Length;
        payload[2] = (byte)((n & 0x7F) | (record ? 0x80 : 0));
        payload[3] = (byte)(n * 2);
        payload[4] = (byte)Slot;
        _sticks.CopyTo(payload, 5);
        if (!record) return new PlayerInputSubPacket(InputPayloadKind.Supersedable, payload);

        uint gameTime = (uint)(n / RecordEvery);
        uint state = (uint)HashCode.Combine(Match, gameTime);
        if (_desync && gameTime >= 20) state ^= 1;
        var r = payload.AsSpan(payload.Length - RecordSize);
        r[0] = (byte)(n * 2);
        r[1] = 1;
        BinaryPrimitives.WriteUInt32BigEndian(r[4..], state);
        BinaryPrimitives.WriteUInt32BigEndian(r[8..], gameTime);
        return new PlayerInputSubPacket(InputPayloadKind.Guaranteed, payload);
    }

    private void Send(ISubPacket subPacket)
    {
        uint ack = _acceptedAny ? _expected - 1 : ReliableConnection.SequenceMax;
        var bytes = PacketEncoder.Encode(new Packet { Header = new PacketHeader(0, 0, _nextSeq, ack), SubPackets = [subPacket] });
        _unacked.Add((_nextSeq++, bytes));
        SendRaw(bytes);
    }

    private void SendRaw(byte[] bytes)
    {
        try { _udp.Send(bytes, bytes.Length); }
        catch (Exception) when (_closing) { }
        catch (SocketException) { }
    }

    private void ReceiveLoop()
    {
        var any = new IPEndPoint(IPAddress.Any, 0);
        while (!_closing)
        {
            byte[] data;
            try { data = _udp.Receive(ref any); }
            catch (SocketException ex) when (ex.SocketErrorCode is SocketError.ConnectionReset or SocketError.ConnectionRefused) { continue; }
            catch (Exception) { return; }
            long arrival = Stopwatch.GetTimestamp();
            lock (_lock) Handle(data, arrival);
        }
    }

    private void Handle(byte[] data, long arrival)
    {
        if (data.Length < 8) return;
        var header = PacketHeader.FromRaw(BinaryPrimitives.ReadUInt32BigEndian(data), BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(4)));
        switch (header.SignalType)
        {
            case SignalType.ConnectionAccept:
                Connected = true;
                return;
            case SignalType.Disconnect:
                _closing = true;
                return;
            case SignalType.ResendRequest:
                ResendRequestsReceived++;
                int sent = 0;
                foreach (var (seq, bytes) in _unacked)
                {
                    if (seq < header.Acknowledgment) continue;
                    SendRaw(bytes);
                    Retransmits++;
                    if (++sent == RetransmitBurst) break;
                }
                return;
        }
        if (!header.IsReliablePacket) return;
        if (header.Acknowledgment < ReliableConnection.SequenceMax)
            _unacked.RemoveAll(p => p.Seq <= header.Acknowledgment);

        if (header.SequenceNumber < _expected)
        {
            Duplicates++;
            return;
        }
        if (header.SequenceNumber > _expected)
        {
            ResendRequestsSent++;
            SendRaw(PacketEncoder.Encode(new ResendRequest(_expected).ToPacket()));
            return;
        }
        _expected++;
        _acceptedAny = true;

        // The relay sends one sub-packet per packet: the kind is the last byte, the payload
        // starts after the header. (PacketDecoder only reads what the relay receives.)
        var kind = (SubPacketType)(data[^1] & ~SyncBlock.SyncFlag);
        switch (kind)
        {
            case SubPacketType.RosterUpdate when data.Length >= 8 + 5:
                _rosterCount = System.Numerics.BitOperations.PopCount(BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(9)));
                RosterUpdates++;
                break;
            case SubPacketType.Readiness when data[8] != 0:
                MatchStarted = true;
                break;
            case SubPacketType.CombinedInputs:
                Ticks++;
                CombinedLog?.Add(data[8..^1]);
                if (_lastTickTicks >= 0) TickIntervalsMs.Add(Stopwatch.GetElapsedTime(_lastTickTicks, arrival).TotalMilliseconds);
                _lastTickTicks = arrival;
                break;
        }
    }
}
