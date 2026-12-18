using System.Text.Json;

namespace ZamboniDedicated;

// Managed mode (a relay supervised by rinkside-node): command line, stdin commands and
// stdout events. No NLog or Dedicated here, so it compiles alone for the isolated test.
// --game-id is for observers (ObserverStream): without it no observer token matches.
public sealed record ManagedArgs(int Port, int MaxPlayers, int TicksPerSecond, int LogLevel, ulong GameId = 0)
{
    // args[0] is "--managed". Returns null and sets error on any bad, missing or unknown flag.
    public static ManagedArgs? Parse(string[] args, out string error)
    {
        int? port = null, maxPlayers = null;
        int tps = 30, logLevel = 2;
        ulong gameId = 0;
        for (var i = 1; i < args.Length; i += 2)
        {
            if (i + 1 >= args.Length || !long.TryParse(args[i + 1], out var value))
            {
                error = $"{args[i]} needs a number";
                return null;
            }
            switch (args[i])
            {
                case "--port" when value is >= 1 and <= 65535: port = (int)value; break;
                case "--max-players" when value is >= 1 and <= 12: maxPlayers = (int)value; break;
                case "--tps" when value is > 0 and <= int.MaxValue: tps = (int)value; break;
                case "--log-level" when value is >= 0 and <= 6: logLevel = (int)value; break;
                case "--game-id" when value > 0: gameId = (ulong)value; break;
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
        return new ManagedArgs(port.Value, maxPlayers.Value, tps, logLevel, gameId);
    }
}

public enum ManagedCommandKind { Join, Stop, Revoke, Kick, Invalid }

public sealed record ManagedCommand(ManagedCommandKind Kind, uint Id = 0, byte Slot = 0, string Ip = "", string Error = "", string Name = "")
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
                // C11: Blaze took this observer out of the game.
                case "revoke":
                    if (root.TryGetProperty("name", out var name) && name.ValueKind == JsonValueKind.String && name.GetString() is { Length: > 0 } nameValue)
                        return new ManagedCommand(ManagedCommandKind.Revoke, Name: nameValue);
                    return Invalid("revoke needs name (string)");
                // Vote kick: the game's other players voted the player in this slot out.
                case "kick":
                    if (root.TryGetProperty("slot", out var kickSlot) && kickSlot.ValueKind == JsonValueKind.Number && kickSlot.TryGetByte(out var kickSlotValue))
                        return new ManagedCommand(ManagedCommandKind.Kick, Slot: kickSlotValue);
                    return Invalid("kick needs slot (u8)");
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
    public static string Revoked(string name) => $"{{\"ev\":\"revoked\",\"name\":{JsonSerializer.Serialize(name)}}}";
    public static string Kicked(byte slot) => $"{{\"ev\":\"kicked\",\"slot\":{slot}}}";
    public const string Stopped = "{\"ev\":\"stopped\"}";
    // A good observer hello: Blaze takes that observer's sign-in only from this address.
    public static string ObserverHello(string name, string ip) =>
        $"{{\"ev\":\"observer_hello\",\"name\":{JsonSerializer.Serialize(name)},\"ip\":{JsonSerializer.Serialize(ip)}}}";
    public static string Error(string msg) => $"{{\"ev\":\"error\",\"msg\":{JsonSerializer.Serialize(msg)}}}";
}
