using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Blaze3SDK;
using BlazeCommon;
using Zamboni3;

// Blue/green slots (Slots.cs): the redirect target file, the match server's outdated list and
// the refusals it brings, the drain's steps and its exit, and the slot header. Runs the built
// blazeserver.dll; nothing touches Program, a database, the network or a game server.
internal static class SlotTests
{
    private static int _failures;

    private static void Check(bool ok, string what)
    {
        if (!ok) { _failures++; Console.WriteLine("FAIL " + what); }
        else Console.WriteLine("ok   " + what);
    }

    private static int? Refused(string name)
    {
        try { Slots.RefuseNewGame(name, "test"); return null; }
        catch (BlazeRpcException e) { return e.ErrorCode; }
    }

    public static int Main()
    {
        RedirectTargets();
        Outdated();
        Drain();
        Header();
        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
    }

    private static void RedirectTargets()
    {
        Check(Slots.ParseTarget("16768") == (null, 16768), "a port alone");
        Check(Slots.ParseTarget(" 127.0.0.1:16768\n") == ("127.0.0.1", 16768), "ip:port, whitespace trimmed");
        Check(Slots.ParseTarget("") == null && Slots.ParseTarget("abc") == null && Slots.ParseTarget("0") == null &&
              Slots.ParseTarget("70000") == null && Slots.ParseTarget("example.invalid:16768") == null,
              "empty, words, port 0, past 65535 and a hostname are no target");
        var file = Path.Combine(Path.GetTempPath(), "rinkside-slot-target-" + Guid.NewGuid().ToString("N"));
        Check(Slots.RedirectTarget(file) == null, "a missing file: this server's own address");
        Check(Slots.RedirectTarget("") == null && Slots.RedirectTarget(null!) == null, "no file set: this server's own address");
        File.WriteAllText(file, "16767\n");
        Check(Slots.RedirectTarget(file) == (null, 16767), "the file read: slot a");
        File.WriteAllText(file, "16768");
        Check(Slots.RedirectTarget(file) == (null, 16768), "read again on the next redirect: slot b");
        File.WriteAllText(file, "garbage");
        Check(Slots.RedirectTarget(file) == null, "an unreadable target: this server's own address");
        File.Delete(file);
    }

    private static void Outdated()
    {
        const int update = (int)Blaze3RpcError.GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH;
        Check(Refused("user_1") == null, "nobody outdated, not draining: a new game is allowed");
        Slots.SetOutdated("""{"players": 2, "outdated": ["user_1", 5, null, ""]}""");
        Check(Slots.IsOutdated("USER_1") && !Slots.IsOutdated("user_2") && !Slots.IsOutdated(null), "the outdated names, any case");
        Check(Refused("User_1") == update && Refused("user_2") == null, "an outdated player's new game is refused, another's is not");
        Slots.SetOutdated("""{"players": 2}""");
        Check(!Slots.IsOutdated("user_1"), "no list: nobody is outdated");
        Slots.SetOutdated("""{"outdated": "user_1"}""");
        Check(!Slots.IsOutdated("user_1"), "not a list: nobody is outdated");
        Slots.SetOutdated("not json");
        Check(!Slots.IsOutdated("user_1"), "an answer that is no JSON: nobody is outdated");
    }

    private static void Drain()
    {
        var t0 = new DateTime(2026, 1, 1, 0, 0, 0, DateTimeKind.Utc);
        var started = 0;
        Slots.DrainStarted += () => started++;
        var games = new List<string> { "game 7 (IN_GAME)" };
        Check(Slots.Tick(t0, false, 180, games) == null && !Slots.Draining && started == 0, "no drain file: not draining");
        Check(Slots.Tick(t0, true, 180, games) == null && Slots.Draining && started == 1, "the file appears: draining, searches ended");
        Check(Refused("user_2") == (int)Blaze3RpcError.GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH, "draining: every new game is refused");
        Check(Slots.Tick(t0.AddMinutes(10), true, 180, games) == null && started == 1, "a game in progress: still waiting");
        Check(Slots.Tick(t0.AddMinutes(11), false, 180, games) == null && !Slots.Draining && Refused("user_2") == null,
              "the file removed: draining stops, new games allowed");
        Check(Slots.Tick(t0.AddMinutes(12), true, 180, games) == null && Slots.Draining && started == 2, "the file again: draining again");
        Check(Slots.Tick(t0.AddMinutes(20), true, 180, new List<string>()) is { } idle && idle.Contains("nothing left"),
              "nothing left in progress: exit");
        Check(Slots.Tick(t0.AddMinutes(12 + 179), true, 180, games) == null, "a minute before DrainMaxMinutes: still waiting");
        Check(Slots.Tick(t0.AddMinutes(12 + 180), true, 180, games) is { } late && late.Contains("DrainMaxMinutes") && late.Contains("game 7"),
              "DrainMaxMinutes passed: exit, naming what is left");
    }

    private static void Header()
    {
        Check(Slots.MatchServerHttp(TimeSpan.FromSeconds(1), "b").DefaultRequestHeaders.GetValues("X-Blaze-Slot").Single() == "b",
              "a slot's match server calls carry X-Blaze-Slot");
        Check(!Slots.MatchServerHttp(TimeSpan.FromSeconds(1), "").DefaultRequestHeaders.Contains("X-Blaze-Slot") &&
              !Slots.MatchServerHttp(TimeSpan.FromSeconds(1), null).DefaultRequestHeaders.Contains("X-Blaze-Slot"),
              "no slot: no header, as before");
    }
}
