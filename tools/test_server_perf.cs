using System.Buffers;
using ZamboniDedicated.Telemetry;

// The server performance pass (branch exp/server-perf) changed how the relay's tick log builds a
// round's line, not what it writes: TickLog.Format must give, byte for byte, what JsonSerializer
// gave for the anonymous object it replaced, for any round (no players to twelve, catch-up or
// not, payloads whose base64 holds '+' and '/', which the default encoder escapes).
internal static class ServerPerfTests
{
    private static int _failures;

    private static void Check(bool ok, string what)
    {
        if (!ok) { _failures++; Console.WriteLine("FAIL " + what); }
        else Console.WriteLine("ok   " + what);
    }

    private static int Main()
    {
        var random = new Random(1234);
        var buffer = new ArrayBufferWriter<byte>();
        int same = 0, rounds = 2000;
        string? firstDiff = null;
        for (int round = 0; round < rounds; round++)
        {
            var line = new TickLog.TickLine
            {
                N = random.NextInt64(0, long.MaxValue / 2),
                CatchUp = random.Next(2) == 1,
                Rv = (byte)random.Next(256)
            };
            int count = random.Next(13);
            var entries = new TickLog.Entry[count];
            for (int i = 0; i < count; i++)
            {
                var payload = new byte[random.Next(0, 40)];
                random.NextBytes(payload);
                // Bytes whose base64 is '+' and '/' (0xFB 0xEF 0xBE -> "++++", 0xFF 0xFF 0xFF -> "////").
                if (payload.Length >= 6 && i % 2 == 0) { payload[0] = 0xFB; payload[1] = 0xEF; payload[2] = 0xBE; payload[3] = payload[4] = payload[5] = 0xFF; }
                entries[i] = new TickLog.Entry((byte)random.Next(12), (byte)random.Next(1, 5), (byte)random.Next(256), payload);
                line.Add(entries[i]);
            }
            var expected = TickLog.Reference(line.N, line.CatchUp, line.Rv, entries);
            var actual = TickLog.Format(line, buffer);
            if (expected == actual) same++;
            else firstDiff ??= $"\n  expected {expected}\n  actual   {actual}";
        }
        Check(same == rounds, $"tick lines byte-identical to JsonSerializer's ({same}/{rounds}){firstDiff}");

        // A line reused from the pool carries nothing of its last round.
        var reused = new TickLog.TickLine { N = 1, Rv = 2 };
        reused.Add(new TickLog.Entry(0, 2, 1, [1, 2, 3]));
        reused.Count = 0;
        reused.N = 9;
        Check(TickLog.Format(reused, buffer) == TickLog.Reference(9, false, 2, []), "a pooled line with no entries writes an empty e");

        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
    }
}
