using System;
using System.IO;
using System.Threading.Tasks;
using ZProtocol;
using Protocol = ZProtocol.ZProtocol;

// Writes each frame exactly as ZProtocol.cs puts it on the wire, one file per frame.
internal static class GenGolden
{
    private static async Task Write(string dir, string name, Func<Stream, Task> send)
    {
        using var ms = new MemoryStream();
        await send(ms);
        File.WriteAllBytes(Path.Combine(dir, name + ".txt"), ms.ToArray());
        Console.WriteLine($"{name}: {ms.Length} bytes");
    }

    private static async Task Main(string[] args)
    {
        string dir = args[0];
        var g = Guid.Parse("0f8fad5b-d9cb-469f-a165-70867728950e");

        await Write(dir, "reserve", s => Protocol.SendCommandAsync(s, new ReserveInstanceCommand(
            new ReserveRequest(42, g, ZamboniTopology.Dedicated, "NHL16_1.00", 12, 3939))));
        await Write(dir, "destroy", s => Protocol.SendCommandAsync(s, new DestroyInstanceCommand(g)));
        await Write(dir, "reset", s => Protocol.SendCommandAsync(s, new ResetAllInstancesCommand(new[] { "NHL16_1.00" })));
        await Write(dir, "joining", s => Protocol.SendCommandAsync(s, new PlayerJoiningCommand("192.0.2.10", 3, g)));
        await Write(dir, "leaving", s => Protocol.SendCommandAsync(s, new PlayerLeavingCommand(3, g)));

        await Write(dir, "reserve_ok", s => Protocol.SendResponseAsync(s,
            new ReserveInstanceResponse(new GameInstanceInfo("192.0.2.1", 17600)) { Status = Status.Ok }));
        await Write(dir, "generic_ok", s => Protocol.SendResponseAsync(s, new GenericResponse { Status = Status.Ok }));
        await Write(dir, "generic_error", s => Protocol.SendResponseAsync(s, new GenericResponse { Status = Status.Error }));
        await Write(dir, "generic_nocapacity", s => Protocol.SendResponseAsync(s, new GenericResponse { Status = Status.NoCapacity }));
    }
}
