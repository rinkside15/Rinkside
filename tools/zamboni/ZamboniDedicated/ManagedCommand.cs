using System.Text.Json;

namespace ZamboniDedicated;

// Managed mode (a relay supervised by rinkside-node): command line, stdin commands and
// stdout events. No NLog or Dedicated here, so it compiles alone for the isolated test.
public sealed record ManagedArgs(int Port, int MaxPlayers, int TicksPerSecond, int LogLevel)
{
    // args[0] is "--managed". Returns null and sets error on any bad, missing or unknown flag.
    public static ManagedArgs? Parse(string[] args, out string error)
    {
        int? port = null, maxPlayers = null;
        int tps = 30, logLevel = 2;
        for (var i = 1; i < args.Length; i += 2)
        {
            if (i + 1 >= args.Length || !int.TryParse(args[i + 1], out var value))
            {
                error = $"{args[i]} needs a number";
                return null;
            }
            switch (args[i])
            {
                case "--port" when value is >= 1 and <= 65535: port = value; break;
                case "--max-players" when value is >= 1 and <= 12: maxPlayers = value; break;
                case "--tps" when value > 0: tps = value; break;
                case "--log-level" when value is >= 0 and <= 6: logLevel = value; break;
                default:
                    error = $"bad argument {args[i]} {args[i + 1]}";
                    return null;
            }
        }
        if (port is null || maxPlayers is null)
        {
            error = "--port and --max-players are required";
            return null;
        }
        error = "";
        return new ManagedArgs(port.Value, maxPlayers.Value, tps, logLevel);
    }
}

public enum ManagedCommandKind { Join, Stop, Invalid }

public sealed record ManagedCommand(ManagedCommandKind Kind, uint Id = 0, byte Slot = 0, string Ip = "", string Error = "")
{
    public static ManagedCommand Parse(string line)
    {
        try
        {
            using var doc = JsonDocument.Parse(line);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("cmd", out var cmd) ||
                cmd.ValueKind != JsonValueKind.String)
                return Invalid("expected an object with a string cmd");
            switch (cmd.GetString())
            {
                case "stop":
                    return new ManagedCommand(ManagedCommandKind.Stop);
                case "join":
                    if (root.TryGetProperty("id", out var id) && id.ValueKind == JsonValueKind.Number && id.TryGetUInt32(out var idValue) &&
                        root.TryGetProperty("slot", out var slot) && slot.ValueKind == JsonValueKind.Number && slot.TryGetByte(out var slotValue) &&
                        root.TryGetProperty("ip", out var ip) && ip.ValueKind == JsonValueKind.String && ip.GetString() is { Length: > 0 } ipValue)
                        return new ManagedCommand(ManagedCommandKind.Join, idValue, slotValue, ipValue);
                    return Invalid("join needs id (u32), slot (u8) and ip (string)");
                default:
                    return Invalid("unknown cmd");
            }
        }
        catch (JsonException)
        {
            return Invalid("not JSON");
        }
    }

    private static ManagedCommand Invalid(string error) => new(ManagedCommandKind.Invalid, Error: error);
}

public static class ManagedEvent
{
    public static string Ready(int port) => $"{{\"ev\":\"ready\",\"port\":{port}}}";
    public static string JoinResult(uint id, bool ok) => $"{{\"ev\":\"join_result\",\"id\":{id},\"ok\":{(ok ? "true" : "false")}}}";
    public static string PlayerLeaving(byte slot) => $"{{\"ev\":\"player_leaving\",\"slot\":{slot}}}";
    public const string PlayStarted = "{\"ev\":\"play_started\"}";
    public const string Stopped = "{\"ev\":\"stopped\"}";
    public static string Error(string msg) => $"{{\"ev\":\"error\",\"msg\":{JsonSerializer.Serialize(msg)}}}";
}
