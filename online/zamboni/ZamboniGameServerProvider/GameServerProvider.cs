using System.Collections.Concurrent;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Text.Json;
using NLog;
using ZamboniDedicated.Telemetry;
using ZProtocol;
using YamlDotNet.Serialization;
using YamlDotNet.Serialization.NamingConventions;
using Protocol = ZProtocol.ZProtocol;

namespace ZamboniGameServerProvider;

public class GameServerProvider
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();
    // Asked of an outside service only when Config.PublicIp is auto (as Program.PublicIp in Blaze).
    // PublicationOnly: a failed lookup is retried at the next reserve instead of cached for good.
    private static readonly Lazy<string> publicIp = new(() => new HttpClient { Timeout = TimeSpan.FromSeconds(10) }
        .GetStringAsync("https://checkip.amazonaws.com/").GetAwaiter().GetResult().Trim(), LazyThreadSafetyMode.PublicationOnly);
    public static string PublicIp => publicIp.Value;

    public static GameServerProviderConfig Config = null!;

    public readonly ConcurrentDictionary<Guid, GameInstance> Servers = new();

    // Play began in a game on its dedicated server (Dedicated.PlayStarted), by the game's UUID.
    // Heard only by a Blaze server running this provider in its own process
    // (StartLocalGameServerProvider): it times ranked forfeits from it.
    public static event Action<Guid>? PlayStarted;

    internal static void RaisePlayStarted(Guid game)
    {
        try { PlayStarted?.Invoke(game); }
        catch (Exception e) { Logger.Warn($"play start of {game}: {e.Message}"); }
    }
    private readonly PortPool _ports;
    private static readonly HttpClient Telemetry = new() { Timeout = TimeSpan.FromSeconds(5) };

    public GameServerProvider()
    {
        InitConfig();
        _ports = new PortPool(Config.PortRangeStart, Config.PortRangeEnd);
    }

    // A structured log line, and the match server's "port_alert" telemetry event when
    // MatchServerUrl is set (one POST, dropped if it fails).
    private void PortAlert(ulong gameId)
    {
        int inUse = _ports.InUse, capacity = _ports.Capacity;
        Logger.Warn($"PORT_ALERT in_use={inUse} capacity={capacity} percent={inUse * 100 / capacity} alert_percent={PortPool.AlertPercent}");
        // In the Blaze process the sink is already on with Blaze's URL and key.
        if (TelemetrySink.Enabled)
        {
            TelemetrySink.Event("relay", gameId, "port_alert", detail: new { in_use = inUse, capacity });
            return;
        }
        if (string.IsNullOrEmpty(Config.MatchServerUrl)) return;
        var line = JsonSerializer.Serialize(new Dictionary<string, object>
        {
            ["v"] = 1, ["src"] = "relay", ["game"] = gameId, ["ts"] = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds(),
            ["kind"] = "event", ["event"] = "port_alert",
            ["detail"] = new Dictionary<string, int> { ["in_use"] = inUse, ["capacity"] = capacity }
        });
        var request = new HttpRequestMessage(HttpMethod.Post, $"{Config.MatchServerUrl.TrimEnd('/')}/api/server/telemetry")
        {
            Content = new StringContent(line + "\n")
        };
        request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/x-ndjson");
        request.Headers.Add("X-Server-Key", Config.MatchServerKey);
        _ = Task.Run(async () =>
        {
            try { using var _ = await Telemetry.SendAsync(request); }
            catch (Exception e) { Logger.Warn($"port_alert telemetry: {e.Message}"); }
        });
    }

    public Task Start()
    {
        _ = Listen();
        return Task.CompletedTask;
    }

    private static void InitConfig()
    {
        const string configFile = "game-server-provider-config.yml";
        var serializer = new SerializerBuilder().WithNamingConvention(PascalCaseNamingConvention.Instance).Build();

        if (!File.Exists(configFile))
        {
            Config = new GameServerProviderConfig();
            File.WriteAllText(configFile, serializer.Serialize(Config));
            Logger.Warn("Config file created: " + configFile);
            return;
        }

        var deserializer = new DeserializerBuilder().WithNamingConvention(PascalCaseNamingConvention.Instance).Build();
        Config = deserializer.Deserialize<GameServerProviderConfig>(File.ReadAllText(configFile));
    }

    private async Task Listen()
    {
        var listener = new TcpListener(IPAddress.Any, Config.ZProtocolPort);
        listener.Start();

        while (true)
        {
            TcpClient client;
            try { client = await listener.AcceptTcpClientAsync(); }
            catch (SocketException e)
            {
                // A connection reset in the backlog or a lack of handles: one failed accept must not end the loop.
                Logger.Warn($"accept failed: {e.Message}");
                await Task.Delay(100);
                continue;
            }

            _ = Task.Run(async () =>
            {
                using (client)
                {
                    var remoteIp = ((IPEndPoint)client.Client.RemoteEndPoint!).Address;

                    if (Config.MatchmakingServerAddresses.Any(ipAddress => ipAddress.Equals(remoteIp)))
                    {
                        try
                        {
                            await using var stream = client.GetStream();

                            var command = await Protocol.ReadCommandAsync(stream);

                            if (command == null)
                            {
                                Logger.Warn("Packet is null");
                                return;
                            }

                            if (command.Version != Protocol.ProtocolVersion)
                            {
                                Logger.Warn($"Version mismatch: {command.Version}");
                                return;
                            }

                            switch (command)
                            {
                                case ReserveInstanceCommand reserve:

                                    // Before a port is taken, so a failed lookup leaks nothing.
                                    string address;
                                    try
                                    {
                                        address = Config.PublicIp.ToLower().Equals("auto") ? PublicIp : Config.PublicIp;
                                    }
                                    catch (Exception e)
                                    {
                                        Logger.Warn($"No public address for game {reserve.Request.GameId}: {e.Message}");
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.Error
                                        });
                                        break;
                                    }

                                    if (!_ports.TryTake(out var port, out var alert))
                                    {
                                        // Blaze then keeps the game as peer hosted (ServerGame.CreateAsync).
                                        Logger.Warn($"No free relay port for game {reserve.Request.GameId}: all {_ports.Capacity} in use");
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.NoCapacity
                                        });
                                        break;
                                    }

                                    if (alert) PortAlert(reserve.Request.GameId);

                                    GameInstance gameInstance;
                                    if (reserve.Request.Topology == ZamboniTopology.Dedicated)
                                    {
                                        Logger.Debug($"GameServerProvider creating a dedicated server on port {port}");
                                        gameInstance = new DedicatedInstance(port, reserve.Request, remoteIp.ToString());
                                    }
                                    else
                                    {
                                        Logger.Debug($"GameServerProvider creating a relay server on port {port}");
                                        gameInstance = new H2HRelayInstance(port, reserve.Request, remoteIp.ToString());
                                    }

                                    Servers.TryAdd(reserve.Request.Guid, gameInstance);
                                    try
                                    {
                                        gameInstance.Start();
                                        await Protocol.SendResponseAsync(stream, new ReserveInstanceResponse(new GameInstanceInfo(address, port))
                                        {
                                            Status = Status.Ok
                                        });
                                    }
                                    catch
                                    {
                                        // Blaze never learns of an instance it got no answer for, so nothing would destroy it.
                                        Servers.TryRemove(new KeyValuePair<Guid, GameInstance>(reserve.Request.Guid, gameInstance));
                                        gameInstance.Stop();
                                        _ports.Return(port);
                                        throw;
                                    }
                                    break;
                                case DestroyInstanceCommand destroy:
                                    if (Servers.TryRemove(destroy.Guid, out var destroyed))
                                    {
                                        destroyed.Stop();
                                        _ports.Return(destroyed.Port);
                                        Logger.Debug($"Destroyed server on port {destroyed.Port}");
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.Ok
                                        });
                                    }
                                    else
                                    {
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.Error
                                        });
                                    }

                                    break;
                                case ResetAllInstancesCommand resetAllInstancesCommand:
                                    var versions = resetAllInstancesCommand.GameProtocolVersions;
                                    foreach (var server in Servers.Values.ToList().Where(server => versions.Contains(server.GameProtocolVersion)))
                                    {
                                        if (Servers.TryRemove(server.Guid, out var removed))
                                        {
                                            removed.Stop();
                                            _ports.Return(server.Port);
                                        }
                                    }

                                    await Protocol.SendResponseAsync(stream, new GenericResponse
                                    {
                                        Status = Status.Ok
                                    });
                                    break;
                                case PlayerJoiningCommand playerJoining:
                                    bool success = false;
                                    if (Servers.TryGetValue(playerJoining.Guid, out var targetServer))
                                    {
                                        success = targetServer.AddJoiningPlayer(playerJoining.Slot, playerJoining.IpAddress);
                                    }

                                    if (success)
                                    {
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.Ok
                                        });
                                    }
                                    else
                                    {
                                        await Protocol.SendResponseAsync(stream, new GenericResponse
                                        {
                                            Status = Status.Error
                                        });
                                    }

                                    break;
                                default:
                                    Logger.Warn($"Unknown command type: {command.GetType().Name}");
                                    break;
                            }
                        }
                        catch (Exception ex)
                        {
                            Logger.Error(ex, "Error processing request");
                        }
                    }
                    else
                    {
                        Logger.Warn("Blocked packet from: " + remoteIp);
                    }
                }
            });
        }
    }

    public static async Task<ResponsePacket?> SendAsync(string ip, ushort port, CommandPacket command)
    {
        try
        {
            using var client = new TcpClient();
            await client.ConnectAsync(ip, port);
            await using var stream = client.GetStream();
            await Protocol.SendCommandAsync(stream, command);
            return await Protocol.ReadResponseAsync(stream);
        }
        catch (Exception e)
        {
            Logger.Warn(e);
            Logger.Warn("Failed to contact server " + ip);
        }

        return null;
    }
}