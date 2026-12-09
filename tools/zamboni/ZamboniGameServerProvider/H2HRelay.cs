using System.Net;
using System.Net.Sockets;

namespace ZamboniGameServerProvider;

// UDP forwarded between the two players Blaze announced (PlayerJoining). A sender is taken
// only from an announced player's address; a new port from that address replaces the
// player's endpoint (a NAT rebinding).
public sealed class H2HRelay(ushort port)
{
    // By slot: the announced address (as a key) and the endpoint the player sends from once seen.
    private readonly Dictionary<byte, (string Key, IPEndPoint? Endpoint)> _players = new();
    private readonly UdpClient _relayUdpClient = new(port);
    private readonly CancellationTokenSource _cts = new();

    public void Start()
    {
        _ = RunAsync();
    }

    public void Stop()
    {
        _cts.Cancel();
        _relayUdpClient.Close();
    }

    // Blaze's join: false once two other slots are announced.
    public bool Announce(byte slot, string ipAddress)
    {
        lock (_players)
        {
            if (!_players.ContainsKey(slot) && _players.Count >= 2) return false;
            _players[slot] = (Key(ipAddress), null);
            return true;
        }
    }

    private async Task RunAsync()
    {
        while (!_cts.IsCancellationRequested)
        {
            try
            {
                var result = await _relayUdpClient.ReceiveAsync(_cts.Token);
                await ProcessPacketAsync(result);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch (ObjectDisposedException)
            {
                break;
            }
            catch (Exception)
            {
                // ignored
            }
        }
    }

    private async Task ProcessPacketAsync(UdpReceiveResult result)
    {
        var target = Route(result.RemoteEndPoint);
        if (target is not null) await _relayUdpClient.SendAsync(result.Buffer, target);
    }

    // Where a datagram from this sender goes; null drops it.
    private IPEndPoint? Route(IPEndPoint sender)
    {
        lock (_players)
        {
            byte? slot = _players.Where(p => sender.Equals(p.Value.Endpoint)).Select(p => (byte?)p.Key).FirstOrDefault();
            if (slot == null)
            {
                var key = Key(sender.Address);
                var same = _players.Where(p => p.Value.Key == key).Select(p => p.Key).ToList();
                // An unbound slot of that address first; with one player there, a new port is its NAT rebinding.
                slot = same.Where(s => _players[s].Endpoint == null).Select(s => (byte?)s).FirstOrDefault()
                       ?? (same.Count == 1 ? (byte?)same[0] : null);
                if (slot == null) return null;
                _players[slot.Value] = (key, sender);
            }

            return _players.Where(p => p.Key != slot).Select(p => p.Value.Endpoint).FirstOrDefault();
        }
    }

    // As Dedicated.JoinKey: every loopback address is this machine (a same-PC test registers
    // 127.0.0.1 from the Blaze connection while the game sends from 127.0.0.2).
    private static string Key(string ipAddress) =>
        IPAddress.TryParse(ipAddress, out var ip) ? Key(ip) : ipAddress;

    private static string Key(IPAddress ip)
    {
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        return IPAddress.IsLoopback(ip) ? "loopback" : ip.ToString();
    }
}
