// End-to-end run of rinkside-node on loopback, driven the way Blaze drives a game server
// provider: the real ZProtocol library, one command per TCP connection. Starts the node,
// which starts a real ZamboniDedicated --managed per match, and checks processes, UDP ports
// and node events. Then the same over the node link (contract C) against Blaze's link server
// (NodeLink.cs): a crashed relay and a killed node void their games, and no forfeit stands.
// Last, a drain deploy (an old node drains beside a new one) and a tick log shipped to the
// match server (tools/matchserver/matchserver.py, started late so the node sees it down).
// Args: <rinkside-node exe> <ZamboniDedicated exe> <scratch dir> <matchserver.py>
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text.Json;
using System.Collections.Concurrent;
using Zamboni3;
using ZProtocol;
using Protocol = ZProtocol.ZProtocol;

internal static class OrchestratorE2E
{
    private const int ControlPort = 47737, PortStart = 47600, PortEnd = 47610, LinkPort = 47740, DrainLinkPort = 47741,
        StorePort = 47870;
    private const string GameProtocol = "NHL16_1.00";

    private static readonly List<JsonElement> Events = new();
    private static readonly HashSet<int> Consumed = new();
    private static readonly List<Process> Relays = new();
    private static readonly List<Process> Nodes = new();
    private static Process node = null!;
    private static int checks;
    private static string nodeExe = "", relayExe = "", dir = "", matchServer = "";

    private static int Main(string[] args)
    {
        (nodeExe, relayExe, dir, matchServer) = (args[0], args[1], args[2], args[3]);
        node = StartNode("node.json", new
        {
            public_host = "127.0.0.1",
            control = new { bind = "127.0.0.1", port = ControlPort },
            port_range_start = PortStart,
            port_range_end = PortEnd,
            relay = new { command = relayExe, work_dir = dir, env = new Dictionary<string, string> { ["NHL_DEDICATED_BIND"] = "127.0.0.1" } },
        });
        try
        {
            Run();
            RunLink();
            RunDrain();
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
            foreach (var n in Nodes.Where(n => !n.HasExited)) n.Kill();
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

    private static Process StartNode(string name, object config)
    {
        var path = Path.Combine(dir, name);
        File.WriteAllText(path, JsonSerializer.Serialize(config));
        var info = new ProcessStartInfo(nodeExe) { RedirectStandardOutput = true, UseShellExecute = false };
        info.ArgumentList.Add("--config");
        info.ArgumentList.Add(path);
        var started = Process.Start(info)!;
        Nodes.Add(started);
        new Thread(() => ReadEvents(started)) { IsBackground = true }.Start();
        return started;
    }

    // Blaze's NodeLinkServer, with ServerFailure wired to ServerFailures the way
    // GameServerEvents wires it to ResultForwarder.
    private static void RunLink()
    {
        var key = RandomNumberGenerator.GetBytes(32);
        var keyFile = Path.Combine(dir, "node.key");
        File.WriteAllText(keyFile, Convert.ToHexString(key));
        var server = new NodeLinkServer(NodeLinkServer.ParseKeys(new[] { $"e2e-1 {Convert.ToHexString(key)}" }));
        var failures = new ServerFailures();
        var failed = new ConcurrentDictionary<Guid, string>();
        server.ServerFailure = (game, why) =>
        {
            failed[game] = why;
            failures.Fail(game);
        };
        server.Log = m => Console.WriteLine("  blaze> " + m);
        server.Start(IPAddress.Loopback, LinkPort);
        try
        {
            Step("8. With link set, the node dials Blaze and opens no control port");
            var linked = StartNode("node-link.json", new
            {
                public_host = "127.0.0.1",
                port_range_start = PortStart,
                port_range_end = PortStart + 3,
                relay = new { command = relayExe, work_dir = dir, env = new Dictionary<string, string> { ["NHL_DEDICATED_BIND"] = "127.0.0.1" } },
                link = new { connect = $"127.0.0.1:{LinkPort}", node_id = "e2e-1", key_file = keyFile, site = "local" },
            });
            Expect("link_up", _ => true);
            Check(Eventually(() => server.Connected("e2e-1")), "Blaze accepted the node's key");
            Check(Send(new DestroyInstanceCommand(Guid.NewGuid())) == null, "no ZProtocol control port answers");

            Step("9. Reserve and join over the link; a crashed relay voids its game");
            var a = Guid.NewGuid();
            var (portA, relayA) = LinkReserve(server, a);
            Check(server.Join(a, 0, "127.0.0.1").Result == "ok", "join over the link answers ok");
            Expect("player_join", e => Uuid(e) == a && e.GetProperty("ok").GetBoolean());
            relayA.Kill();
            Check(Eventually(() => failed.ContainsKey(a)), $"server failure for the crashed relay's game: {failed.GetValueOrDefault(a)}");
            var refused = failures.ForfeitStands(a.ToString(), TimeSpan.FromSeconds(30));
            Check(refused.Wait(1000) && !refused.Result, "the game is void: a forfeit for it is refused at once");
            Check(server.Destroy(a).Result == "ok", "Destroy of the crashed instance reaches the node");
            Check(!UdpBound(portA), $"UDP {portA} is free");

            Step("10. Node killed: Blaze loses it after 5 s, voids its game and cancels the waiting forfeit");
            var b = Guid.NewGuid();
            var (_, relayB) = LinkReserve(server, b);
            // A player's game dropped as the host died: Blaze started the forfeit wait (30 s).
            var forfeit = failures.ForfeitStands(b.ToString(), TimeSpan.FromSeconds(30));
            var clock = Stopwatch.StartNew();
            linked.Kill();
            Check(relayB.WaitForExit(5000), $"relay {relayB.Id} exited with its node (stdin EOF)");
            Check(Eventually(() => failed.ContainsKey(b), 10000), $"server failure for the node's game: {failed.GetValueOrDefault(b)}");
            Check(clock.ElapsedMilliseconds is > 4000 and < 8000, $"heartbeat lost after {clock.ElapsedMilliseconds} ms");
            Check(forfeit.Wait(1000) && !forfeit.Result, "no forfeit: the waiting forfeit was cancelled");
            Check(!server.Connected("e2e-1") && server.Games("e2e-1").Count == 0, "the node and its games are forgotten");
            Check(failed.Count == 2, "exactly the games on the crashed relay and the killed node were voided");
        }
        finally
        {
            server.Stop();
        }
    }

    // Two nodes on one host during a deploy: each its own node id and half of the port range.
    private static object LinkNode(string id, int from, int to, string keyFile, int linkPort, object? extra = null)
    {
        var config = new Dictionary<string, object>
        {
            ["public_host"] = "127.0.0.1",
            ["port_range_start"] = from,
            ["port_range_end"] = to,
            ["relay"] = new { command = relayExe, work_dir = dir, env = new Dictionary<string, string> { ["NHL_DEDICATED_BIND"] = "127.0.0.1" } },
            ["link"] = new { connect = $"127.0.0.1:{linkPort}", node_id = id, key_file = keyFile, site = "local" },
        };
        if (extra != null)
            foreach (var p in extra.GetType().GetProperties()) config[p.Name] = p.GetValue(extra)!;
        return config;
    }

    private static void RunDrain()
    {
        var key = Convert.ToHexString(RandomNumberGenerator.GetBytes(32));
        var keyFile = Path.Combine(dir, "deploy.key");
        File.WriteAllText(keyFile, key);
        // Blaze's NodeKeysFile; the match server reads the same file for tick-log posts.
        var keysFile = Path.Combine(dir, "node-keys.txt");
        File.WriteAllText(keysFile, $"e2e-a {key}\ne2e-b {key}\n");
        var server = new NodeLinkServer(NodeLinkServer.ParseKeys(File.ReadAllLines(keysFile)));
        server.Log = m => Console.WriteLine("  blaze> " + m);
        server.Start(IPAddress.Loopback, DrainLinkPort);
        Process? store = null;
        try
        {
            Step("11. Drain deploy: old node a drains beside new node b, which takes the new games");
            var drainFile = Path.Combine(dir, "drain-a");
            var nodeA = StartNode("node-a.json", LinkNode("e2e-a", PortStart, PortStart + 3, keyFile, DrainLinkPort, new { drain_file = drainFile }));
            Expect("link_up", e => e.GetProperty("node").GetString() == "e2e-a");
            var g1 = Guid.NewGuid();
            var (port1, _) = LinkReserve(server, g1);
            Check(port1 < PortStart + 3, $"game 1 on node a (port {port1})");
            var tickDir = Path.Combine(dir, "ticks-b");
            var nodeB = StartNode("node-b.json", LinkNode("e2e-b", PortStart + 3, PortStart + 6, keyFile, DrainLinkPort,
                new { ticklog = new { dir = tickDir, url = $"http://127.0.0.1:{StorePort}" } }));
            Expect("link_up", e => e.GetProperty("node").GetString() == "e2e-b");
            File.WriteAllText(drainFile, "");
            Expect("drain_started", e => e.GetProperty("by").GetString() == "drain_file" && e.GetProperty("instances").GetInt32() == 1);
            var g2 = Guid.NewGuid();
            var (port2, _) = LinkReserve(server, g2);
            Check(port2 >= PortStart + 3, $"game 2 placed on node b (port {port2}), not on the draining node a");
            Check(server.Join(g1, 0, "127.0.0.1").Result == "ok", "the draining node still serves its running game");
            Thread.Sleep(500);
            Check(!nodeA.HasExited, "node a stays up while it has a game");
            Check(server.Destroy(g1).Result == "ok", "game 1 destroyed");
            Expect("drained", _ => true);
            Check(nodeA.WaitForExit(5000) && nodeA.ExitCode == 0, "node a exited with code 0 once idle");
            Check(!File.Exists(drainFile), "the drain trigger is cleared for the next deploy");
            Check(server.Connected("e2e-b") && !nodeB.HasExited, "node b runs on");

            Step("12. Node b ships game 2's tick log; the match server is down at first");
            Expect("ticklog_store_down", e => Uuid(e) == g2);
            store = StartStore(keysFile);
            Expect("ticklog_store_up", e => Uuid(e) == g2);
            var shipped = Path.Combine(dir, "ticklogs", $"{g2}.jsonl");
            Check(Eventually(() => File.Exists(shipped) && File.ReadAllText(shipped).StartsWith("{\"t\":")
                                   && File.ReadAllText(shipped).Contains("\"k\":\"setup\"")), "the relay's setup line reached the match server");
            Check(server.Destroy(g2).Result == "ok", "game 2 destroyed");
            var done = Expect("ticklog_shipped", e => Uuid(e) == g2);
            var lines = File.ReadAllLines(shipped);
            Check(lines.Length >= 2 && lines[^1].Contains("\"k\":\"end\""), $"the relay's end line was shipped too: {lines[^1]}");
            Check(done.GetProperty("bytes").GetInt64() == new FileInfo(shipped).Length && done.GetProperty("dropped").GetInt64() == 0,
                  "the node shipped every byte the match server holds");
            Check(!Directory.Exists(Path.Combine(tickDir, g2.ToString())), "the instance's tick-log directory is gone");
            nodeB.Kill();
        }
        finally
        {
            server.Stop();
            if (store is { HasExited: false }) store.Kill();
        }
    }

    private static Process StartStore(string keysFile)
    {
        var info = new ProcessStartInfo("python") { UseShellExecute = false, RedirectStandardError = true };
        foreach (var a in new[] { matchServer, "--db", Path.Combine(dir, "matchserver.db"), "--host", "127.0.0.1",
                     "--http-port", StorePort.ToString(), "--relay-port", "0", "--tunnel-port", "0", "--node-keys", keysFile })
            info.ArgumentList.Add(a);
        var store = Process.Start(info)!;
        store.ErrorDataReceived += (_, _) => { };
        store.BeginErrorReadLine();
        Check(Eventually(() =>
        {
            try { using var c = new TcpClient(); c.Connect(IPAddress.Loopback, StorePort); return true; }
            catch (SocketException) { return false; }
        }, 15000), $"match server up on {StorePort}");
        return store;
    }

    private static (int Port, Process Relay) LinkReserve(NodeLinkServer server, Guid guid)
    {
        var (status, host, port) = server.Reserve("local", 42, guid, "dedicated", GameProtocol, 12).Result;
        Check(status == "ok" && host == "127.0.0.1", $"reserve over the link answers ok: {status} {host}:{port}");
        var ready = Expect("instance_ready", e => Uuid(e) == guid);
        Check(ready.GetProperty("port").GetInt32() == port, "instance_ready names the same port");
        var relay = Process.GetProcessById(ready.GetProperty("pid").GetInt32());
        Relays.Add(relay);
        return (port, relay);
    }

    private static bool Eventually(Func<bool> condition, int ms = 5000)
    {
        var clock = Stopwatch.StartNew();
        while (clock.ElapsedMilliseconds < ms && !condition()) Thread.Sleep(20);
        return condition();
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

    private static void ReadEvents(Process node)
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
