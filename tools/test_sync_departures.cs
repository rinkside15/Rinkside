using System.Buffers.Binary;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using ZamboniDedicated;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;

// Real relay and UDP clients: contributors leave while a sync vote waits for the others.
// The tick log and console transcript are kept by test_sync_departures.ps1 for inspection.
internal static class SyncDepartures
{
    private sealed class Game : IDisposable
    {
        private readonly UdpClient _udp = new(new IPEndPoint(IPAddress.Loopback, 0));
        private readonly IPEndPoint _server;
        private uint _seq = 256, _ack = ReliableConnection.SequenceMax;
        private readonly HashSet<uint> _seen = new();
        private readonly uint _id;
        public bool Accepted, Started;
        public uint Mask;
        public int Combined;

        public Game(IPEndPoint server, uint id) { _server = server; _id = id; }
        private void Raw(Packet packet)
        {
            var data = PacketEncoder.Encode(packet);
            _udp.Send(data, data.Length, _server);
        }
        public void Connect() => Raw(new ConnectPacket(_id).ToPacket());
        public void Leave() => Raw(new DisconnectPacket(_id).ToPacket());
        public void Send(ISubPacket sub) => Raw(new Packet
        {
            Header = new PacketHeader(0, 0, _seq++, _ack), SubPackets = [sub]
        });
        public void Input(uint time)
        {
            var payload = new byte[17];
            payload[0] = 17;
            payload[2] = 0x80;
            BinaryPrimitives.WriteUInt32BigEndian(payload.AsSpan(9), 0x12345678);
            BinaryPrimitives.WriteUInt32BigEndian(payload.AsSpan(13), time);
            Send(new PlayerInputSubPacket(InputPayloadKind.Guaranteed, payload));
        }
        public void Pump()
        {
            while (_udp.Available > 0)
            {
                var peer = new IPEndPoint(IPAddress.Any, 0);
                var data = _udp.Receive(ref peer);
                var header = PacketHeader.FromRaw(BinaryPrimitives.ReadUInt32BigEndian(data),
                                                   BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(4)));
                if (header.SignalType == SignalType.ConnectionAccept) Accepted = true;
                if (!header.IsReliablePacket || !_seen.Add(header.SequenceNumber)) continue;
                _ack = header.SequenceNumber;
                switch ((SubPacketType)(data[^1] & ~SyncBlock.SyncFlag))
                {
                    case SubPacketType.RosterUpdate: Mask = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(9)); break;
                    case SubPacketType.Readiness when data[8] != 0: Started = true; break;
                    case SubPacketType.CombinedInputs: ++Combined; break;
                }
            }
        }
        public void Dispose() => _udp.Dispose();
    }

    private static void Check(bool ok, string message)
    {
        Console.WriteLine($"{(ok ? "PASS" : "FAIL")} {message}");
        if (!ok) throw new Exception(message);
    }

    public static int Main()
    {
        // Cover two schedules with the same test: the default clock and the precise clock.
        using var portProbe = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        int port = ((IPEndPoint)portProbe.Client.LocalEndPoint!).Port;
        portProbe.Close();
        var relay = new Dedicated(30, 6, port, standalone: true, gameId: 99125);
        var games = Enumerable.Range(0, 6).Select(i => new Game(new IPEndPoint(IPAddress.Loopback, port), (uint)(i + 1))).ToArray();
        using var stopped = new ManualResetEventSlim();
        relay.Stopped += _ => stopped.Set();
        var clock = Stopwatch.StartNew();
        relay.Start();
        try
        {
            void Wait(Func<bool> done, string step, Action? send = null)
            {
                long until = clock.ElapsedMilliseconds + 5000;
                do
                {
                    send?.Invoke();
                    foreach (var g in games) g.Pump();
                    if (done()) return;
                    Thread.Sleep(20);
                } while (clock.ElapsedMilliseconds < until);
                throw new Exception("Timed out: " + step);
            }
            // Connect in order so the test knows the slots whose votes will become stale.
            foreach (var g in games) Wait(() => g.Accepted, "connect", g.Connect);
            Wait(() => games.All(g => g.Mask == 0x3F), "six-player roster");
            foreach (var g in games) g.Send(new ReadinessSubPacket(true));
            Wait(() => games.All(g => g.Started), "match start");
            Check(true, "six games connected and started over UDP");

            for (int i = 0; i < 3; ++i) games[i].Input(957);
            // Let these inputs reach the relay before their senders disconnect.
            long leaveAt = clock.ElapsedMilliseconds + 200;
            Wait(() => clock.ElapsedMilliseconds >= leaveAt, "pending votes");
            for (int i = 0; i < 3; ++i) games[i].Leave();
            var survivors = games.Skip(3).ToArray();
            Wait(() => survivors.All(g => g.Mask == 0x38), "departed-player roster");
            Check(true, "three contributors left before the pending vote expired");
            int[] before = survivors.Select(g => g.Combined).ToArray();
            long endAt = clock.ElapsedMilliseconds + 3500;
            uint time = 10000;
            Wait(() => clock.ElapsedMilliseconds >= endAt, "continue after vote timeout", () =>
            {
                foreach (var g in survivors) g.Input(time);
                time += 33;
            });
            Check(survivors.Select((g, i) => g.Combined - before[i]).All(n => n >= 60),
                  "all remaining games kept receiving input rounds beyond the sync-vote timeout");
            Check(survivors.All(g => g.Mask == 0x38), "no remaining player was removed");
            Console.WriteLine("result: PASS");
            return 0;
        }
        finally
        {
            relay.Stop();
            try { Check(stopped.Wait(5000), "relay shut down cleanly"); }
            finally { foreach (var g in games) g.Dispose(); }
        }
    }
}
