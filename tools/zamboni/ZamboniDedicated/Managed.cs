using System.Net.Sockets;
using System.Text;
using NLog;
using NLog.Layouts;

namespace ZamboniDedicated;

// `ZamboniDedicated --managed ...`: one relay per match, a child of rinkside-node, which talks
// JSON lines on stdin/stdout (contract B in the orchestrator design). Logs go to stderr only.
internal static class Managed
{
    private const int ExitOk = 0, ExitBadArgs = 2, ExitBindFailed = 3, ExitStopTimeout = 4;
    // The node expects an exit within 2 s of stop; leave room for the exit itself.
    private const int StopGraceMs = 1500;

    private static readonly StreamWriter Stdout = new(Console.OpenStandardOutput(), new UTF8Encoding(false))
        { AutoFlush = true, NewLine = "\n" };

    public static int Run(string[] args)
    {
        var parsed = ManagedArgs.Parse(args, out var error);
        if (parsed is null)
        {
            Console.Error.WriteLine($"ERROR: {error}");
            return ExitBadArgs;
        }

        var layout = new SimpleLayout("[${longdate}][${callsite-filename:includeSourcePath=false}(${callsite-linenumber})][${level:uppercase=true}]: ${message:withexception=true}");
        LogManager.Setup().LoadConfiguration(builder =>
            builder.ForLogger().FilterMinLevel(LogLevel.FromOrdinal(parsed.LogLevel)).WriteToConsole(layout, stderr: true));
        var logger = LogManager.GetCurrentClassLogger();

        Dedicated server;
        try
        {
            server = new Dedicated(parsed.TicksPerSecond, parsed.MaxPlayers, parsed.Port, standalone: false, parsed.GameId);
        }
        catch (SocketException e)
        {
            logger.Error($"UDP bind on port {parsed.Port} failed: {e.Message}");
            return ExitBindFailed;
        }

        var stopped = new ManualResetEventSlim();
        var stopRequested = new ManualResetEventSlim();
        server.PlayerLeavingAction += slot => Emit(ManagedEvent.PlayerLeaving(slot));
        server.PlayStarted += () => Emit(ManagedEvent.PlayStarted);
        ObserverStream.Hello += (_, name, ip) => Emit(ManagedEvent.ObserverHello(name, ip.ToString()));
        server.Stopped += _ =>
        {
            Emit(ManagedEvent.Stopped);
            stopped.Set();
        };
        server.Start();
        Emit(ManagedEvent.Ready(parsed.Port));
        logger.Info($"Managed relay: TPS {parsed.TicksPerSecond}, max players {parsed.MaxPlayers}, port {parsed.Port}");

        Console.CancelKeyPress += (_, e) =>
        {
            e.Cancel = true;
            stopRequested.Set();
        };
        new Thread(() => ReadCommands(server, stopRequested)) { IsBackground = true, Name = "StdinThread" }.Start();

        WaitHandle.WaitAny(new[] { stopped.WaitHandle, stopRequested.WaitHandle });
        if (stopped.IsSet) return ExitOk; // stopped by itself: last player gone or idle
        server.Stop();
        if (stopped.Wait(StopGraceMs)) return ExitOk;
        logger.Warn($"Stop requested but the relay did not stop within {StopGraceMs} ms; exiting anyway");
        return ExitStopTimeout;
    }

    private static void ReadCommands(Dedicated server, ManualResetEventSlim stopRequested)
    {
        using var stdin = new StreamReader(Console.OpenStandardInput(), new UTF8Encoding(false));
        while (stdin.ReadLine() is { } line)
        {
            var command = ManagedCommand.Parse(line);
            switch (command.Kind)
            {
                case ManagedCommandKind.Join:
                    Emit(ManagedEvent.JoinResult(command.Id, server.AddJoiningPlayer(command.Slot, command.Ip)));
                    break;
                case ManagedCommandKind.Stop:
                    stopRequested.Set();
                    return;
                case ManagedCommandKind.Revoke:
                    server.RevokeObserver(command.Name);
                    Emit(ManagedEvent.Revoked(command.Name));
                    break;
                case ManagedCommandKind.Kick:
                    server.KickByVote(command.Slot);
                    Emit(ManagedEvent.Kicked(command.Slot));
                    break;
                default:
                    Emit(ManagedEvent.Error(command.Error));
                    break;
            }
        }
        // EOF: the node closed stdin or died, so the relay must not outlive it.
        stopRequested.Set();
    }

    private static void Emit(string line)
    {
        lock (Stdout) Stdout.WriteLine(line);
    }
}
