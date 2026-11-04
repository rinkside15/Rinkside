// End-to-end run of rinkside-node on loopback, driven the way Blaze drives a game server
// provider: the real ZProtocol library, one command per TCP connection. Starts the node,
// which starts a real ZamboniDedicated --managed per match, and checks processes, UDP ports
// and node events. Args: <rinkside-node exe> <ZamboniDedicated exe> <scratch dir>
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;
using System.Net;
using System.Net.Sockets;
using System.Text.Json;
using ZProtocol;
using Protocol = ZProtocol.ZProtocol;

internal static class OrchestratorE2E
{
    private const int ControlPort = 47737, PortStart = 47600, PortEnd = 47610;
    private const string GameProtocol = "NHL16_1.00";

    private static readonly List<JsonElement> Events = new();
    private static readonly HashSet<int> Consumed = new();
    private static readonly List<Process> Relays = new();
    private static Process node = null!;
    private static int checks;

    private static int Main(string[] args)
    {
        var dir = args[2];
        var config = Path.Combine(dir, "node.json");
        File.WriteAllText(config, JsonSerializer.Serialize(new
        {
            public_host = "127.0.0.1",
            control = new { bind = "127.0.0.1", port = ControlPort },
            port_range_start = PortStart,
            port_range_end = PortEnd,
            relay = new { command = args[1], work_dir = dir, env = new Dictionary<string, string> { ["NHL_DEDICATED_BIND"] = "127.0.0.1" } },
        }));
        var info = new ProcessStartInfo(args[0]) { RedirectStandardOutput = true, UseShellExecute = false };
        info.ArgumentList.Add("--config");
        info.ArgumentList.Add(config);
        node = Process.Start(info)!;
        new Thread(ReadEvents) { IsBackground = true }.Start();
        try
        {
            Run();
            Console.WriteLine($"Orchestrator end-to-end run: {checks} checks passed");
            return 0;
        }
        catch (Exception e)
        {
            Console.WriteLine(e.Message);
            return 1;
        }
        finally
        {
            if (!node.HasExited) node.Kill();
            foreach (var relay in Relays.Where(r => !r.HasExited)) relay.Kill();
        }
    }

    private static void Run()
    {
        Expect("node_started", _ => true);

        Step("1. Reserve starts a managed ZamboniDedicated on an allocated port");
        var a = Guid.NewGuid();
        var (port, relay) = Reserve(a);
        Check(relay.ProcessName == "ZamboniDedicated", $"pid {relay.Id} is {relay.ProcessName}");
        var commandLine = CommandLine(relay.Id);
        Check(commandLine.Contains($"--managed --port {port} --max-players 12"), $"command line: {commandLine}");
        Check(UdpBound(port), $"UDP 127.0.0.1:{port} is bound by the relay");

        Step("2. PlayerJoining reaches the relay");
        Check(Status(Send(new PlayerJoiningCommand("127.0.0.1", 0, a))) == ZProtocol.Status.Ok, "PlayerJoining answers Ok");
        Expect("player_join", e => Uuid(e) == a && e.GetProperty("ok").GetBoolean());

        Step("3. DestroyInstance stops the relay and frees the port");
        Check(Status(Send(new DestroyInstanceCommand(a))) == ZProtocol.Status.Ok, "Destroy answers Ok");
        Expect("instance_stopped", e => Uuid(e) == a && e.GetProperty("requested").GetBoolean());
        Check(relay.WaitForExit(5000), $"pid {relay.Id} exited");
        Check(!UdpBound(port), $"UDP {port} is free");
        Check(Status(Send(new DestroyInstanceCommand(a))) == ZProtocol.Status.Error, "a second Destroy answers Error");

        Step("4. ResetAllInstances stops two instances");
        var (b, c) = (Guid.NewGuid(), Guid.NewGuid());
        var (portB, relayB) = Reserve(b);
        var (portC, relayC) = Reserve(c);
        Check(Status(Send(new ResetAllInstancesCommand(new[] { GameProtocol }))) == ZProtocol.Status.Ok, "ResetAll answers Ok");
        Expect("reset", e => e.GetProperty("stopped").GetInt32() == 2);
        Expect("instance_stopped", e => Uuid(e) == b);
        Expect("instance_stopped", e => Uuid(e) == c);
        Check(relayB.WaitForExit(5000) && relayC.WaitForExit(5000), "both relays exited");
        Check(!UdpBound(portB) && !UdpBound(portC), $"UDP {portB} and {portC} are free");

        Step("5. A relay killed by hand is noticed and logged; Destroy frees its port");
        var d = Guid.NewGuid();
        var (portD, relayD) = Reserve(d);
        relayD.Kill();
        Expect("instance_exit", e => Uuid(e) == d && e.GetProperty("abnormal").GetBoolean());
        Check(Status(Send(new PlayerJoiningCommand("127.0.0.1", 0, d))) == ZProtocol.Status.Error, "a join to the crashed instance answers Error");
        Check(Status(Send(new DestroyInstanceCommand(d))) == ZProtocol.Status.Ok, $"Destroy of the crashed instance answers Ok (port {portD})");

        Step($"6. Filling the {PortEnd - PortStart}-port range raises port_alert at 80%");
        var all = new List<Guid>();
        for (var n = 1; n <= PortEnd - PortStart; n++)
        {
            all.Add(Guid.NewGuid());
            Reserve(all[^1]);
            if (n == 7) Check(!Has("port_alert"), "no port_alert at 7 of 10");
        }
        var alert = Expect("port_alert", _ => true);
        Check(alert.GetProperty("in_use").GetInt32() == 8, $"port_alert at 8 in use: {alert}");
        Check(Events.Count(e => Name(e) == "port_alert") == 1, "port_alert fired once");
        // Every port was reserved again, so none leaked in steps 1-5 (the crashed one included).
        var refused = Send(new ReserveInstanceCommand(Request(Guid.NewGuid())));
        Check(Status(refused) == ZProtocol.Status.NoCapacity, "the 11th reserve answers NoCapacity");
        Expect("no_capacity", _ => true);
        Check(Status(Send(new ResetAllInstancesCommand(new[] { GameProtocol }))) == ZProtocol.Status.Ok, "ResetAll answers Ok");
        Expect("port_alert_cleared", _ => true);
        Expect("reset", e => e.GetProperty("stopped").GetInt32() == 10);
        Check(Relays.All(r => r.WaitForExit(5000)), "every relay exited");

        Step("7. When the node dies, its relays exit (stdin EOF)");
        var (_, orphan) = Reserve(Guid.NewGuid());
        node.Kill();
        Check(orphan.WaitForExit(5000), $"relay {orphan.Id} exited after the node was killed");
    }

    // GameServerProvider.SendAsync, which Blaze uses for every provider command.
    private static ResponsePacket? Send(CommandPacket command)
    {
        try
        {
            using var client = new TcpClient();
            client.Connect(IPAddress.Loopback, ControlPort);
            using var stream = client.GetStream();
            Protocol.SendCommandAsync(stream, command).Wait();
            return Protocol.ReadResponseAsync(stream).Result;
        }
        catch (Exception)
        {
            return null;
        }
    }

    // The request ServerGame.cs builds: Dedicated topology, 6 + 6 slots, Blaze's ZProtocol port.
    private static ReserveRequest Request(Guid guid) =>
        new(42, guid, ZamboniTopology.Dedicated, GameProtocol, 12, 3939);

    private static (int Port, Process Relay) Reserve(Guid guid)
    {
        var response = Send(new ReserveInstanceCommand(Request(guid))) as ReserveInstanceResponse;
        Check(response is { Status: ZProtocol.Status.Ok, GameInstanceInfo.Host: "127.0.0.1" }, $"Reserve answers Ok: {response}");
        var port = response!.GameInstanceInfo.Port;
        Check(port is >= PortStart and < PortEnd, $"port {port} is in [{PortStart}, {PortEnd})");
        var ready = Expect("instance_ready", e => Uuid(e) == guid);
        Check(ready.GetProperty("port").GetInt32() == port, "instance_ready names the same port");
        var relay = Process.GetProcessById(ready.GetProperty("pid").GetInt32());
        Relays.Add(relay);
        return (port, relay);
    }

    private static ZProtocol.Status? Status(ResponsePacket? response) => response?.Status;

    private static bool UdpBound(int port)
    {
        try
        {
            new UdpClient(new IPEndPoint(IPAddress.Loopback, port)).Dispose();
            return false;
        }
        catch (SocketException)
        {
            return true;
        }
    }

    private static string CommandLine(int pid)
    {
        var info = new ProcessStartInfo("powershell", $"-NoProfile -Command \"(Get-CimInstance Win32_Process -Filter 'ProcessId={pid}').CommandLine\"")
            { RedirectStandardOutput = true, UseShellExecute = false };
        using var ps = Process.Start(info)!;
        var text = ps.StandardOutput.ReadToEnd().Trim();
        ps.WaitForExit();
        return text;
    }

    private static void ReadEvents()
    {
        while (node.StandardOutput.ReadLine() is { } line)
        {
            var e = JsonDocument.Parse(line).RootElement.Clone();
            if (Name(e) != "relay_log") Console.WriteLine("  node> " + line);
            lock (Events) Events.Add(e);
        }
    }

    private static string? Name(JsonElement e) => e.GetProperty("event").GetString();

    private static Guid? Uuid(JsonElement e) =>
        e.TryGetProperty("uuid", out var u) && Guid.TryParse(u.GetString(), out var g) ? g : null;

    private static bool Has(string name)
    {
        lock (Events) return Events.Any(e => Name(e) == name);
    }

    // The first unconsumed event of this name matching the predicate, within 10 s.
    private static JsonElement Expect(string name, Func<JsonElement, bool> match)
    {
        var deadline = Stopwatch.StartNew();
        while (deadline.ElapsedMilliseconds < 10000)
        {
            lock (Events)
            {
                for (var i = 0; i < Events.Count; i++)
                {
                    if (Consumed.Contains(i) || Name(Events[i]) != name || !match(Events[i])) continue;
                    Consumed.Add(i);
                    checks++;
                    Console.WriteLine($"PASS: event {name}");
                    return Events[i];
                }
            }
            Thread.Sleep(20);
        }
        throw new Exception($"FAIL: no {name} event within 10 s");
    }

    private static void Step(string title) => Console.WriteLine("== " + title);

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception("FAIL: " + message);
        checks++;
        Console.WriteLine("PASS: " + message);
    }
}
