using System;
using ZamboniDedicated;

internal static class ManagedRelayTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    public static void Main()
    {
        int count = 0;

        var args = ManagedArgs.Parse(new[] { "--managed", "--port", "17600", "--max-players", "12" }, out var error);
        Check(args == new ManagedArgs(17600, 12, 30, 2) && error == "", $"defaults: {args} {error}");
        args = ManagedArgs.Parse(new[] { "--managed", "--max-players", "2", "--tps", "60", "--log-level", "0", "--port", "1" }, out _);
        Check(args == new ManagedArgs(1, 2, 60, 0), $"all flags in any order: {args}");
        ++count;
        foreach (var bad in new[]
                 {
                     new[] { "--managed" },
                     new[] { "--managed", "--port", "17600" },
                     new[] { "--managed", "--max-players", "12" },
                     new[] { "--managed", "--port", "0", "--max-players", "12" },
                     new[] { "--managed", "--port", "65536", "--max-players", "12" },
                     new[] { "--managed", "--port", "17600", "--max-players", "13" },
                     new[] { "--managed", "--port", "17600", "--max-players", "0" },
                     new[] { "--managed", "--port", "17600", "--max-players", "12", "--tps", "0" },
                     new[] { "--managed", "--port", "17600", "--max-players", "12", "--log-level", "7" },
                     new[] { "--managed", "--port", "17600", "--max-players", "12", "--log-level" },
                     new[] { "--managed", "--port", "x", "--max-players", "12" },
                     new[] { "--managed", "--port", "17600", "--max-players", "12", "--standalone", "1" },
                 })
        {
            Check(ManagedArgs.Parse(bad, out error) is null && error != "", "rejected: " + string.Join(' ', bad));
            ++count;
        }

        var join = ManagedCommand.Parse("{\"cmd\":\"join\",\"id\":7,\"slot\":3,\"ip\":\"192.0.2.10\"}");
        Check(join == new ManagedCommand(ManagedCommandKind.Join, 7, 3, "192.0.2.10"), $"join: {join}");
        join = ManagedCommand.Parse("{\"ip\":\"192.0.2.10\",\"extra\":[1],\"slot\":255,\"cmd\":\"join\",\"id\":4294967295}");
        Check(join == new ManagedCommand(ManagedCommandKind.Join, uint.MaxValue, 255, "192.0.2.10"), $"join, any order, extras ignored: {join}");
        Check(ManagedCommand.Parse("{\"cmd\":\"stop\"}").Kind == ManagedCommandKind.Stop, "stop");
        count += 3;
        foreach (var bad in new[]
                 {
                     "", "garbage", "[]", "{}", "{\"cmd\":1}", "{\"cmd\":\"STOP\"}", "{\"cmd\":\"assign\"}",
                     "{\"cmd\":\"join\",\"slot\":3,\"ip\":\"192.0.2.10\"}",
                     "{\"cmd\":\"join\",\"id\":-1,\"slot\":3,\"ip\":\"192.0.2.10\"}",
                     "{\"cmd\":\"join\",\"id\":\"7\",\"slot\":3,\"ip\":\"192.0.2.10\"}",
                     "{\"cmd\":\"join\",\"id\":7,\"slot\":256,\"ip\":\"192.0.2.10\"}",
                     "{\"cmd\":\"join\",\"id\":7,\"slot\":1.5,\"ip\":\"192.0.2.10\"}",
                     "{\"cmd\":\"join\",\"id\":7,\"slot\":3,\"ip\":\"\"}",
                     "{\"cmd\":\"join\",\"id\":7,\"slot\":3,\"ip\":null}",
                     "{\"cmd\":\"stop\"} trailing",
                 })
        {
            var parsed = ManagedCommand.Parse(bad);
            Check(parsed.Kind == ManagedCommandKind.Invalid && parsed.Error != "", $"invalid: {bad} -> {parsed}");
            ++count;
        }

        foreach (var (actual, expected) in new[]
                 {
                     (ManagedEvent.Ready(17600), "{\"ev\":\"ready\",\"port\":17600}"),
                     (ManagedEvent.JoinResult(7, true), "{\"ev\":\"join_result\",\"id\":7,\"ok\":true}"),
                     (ManagedEvent.JoinResult(uint.MaxValue, false), "{\"ev\":\"join_result\",\"id\":4294967295,\"ok\":false}"),
                     (ManagedEvent.PlayerLeaving(3), "{\"ev\":\"player_leaving\",\"slot\":3}"),
                     (ManagedEvent.PlayStarted, "{\"ev\":\"play_started\"}"),
                     (ManagedEvent.Stopped, "{\"ev\":\"stopped\"}"),
                     (ManagedEvent.Error("bad \"line\"\n"), "{\"ev\":\"error\",\"msg\":\"bad \\u0022line\\u0022\\n\"}"),
                 })
        {
            Check(actual == expected, $"event: {actual} != {expected}");
            ++count;
        }

        Console.WriteLine($"Managed relay protocol: {count} checks passed");
    }
}
