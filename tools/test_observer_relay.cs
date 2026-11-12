using System.Buffers.Binary;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using ZamboniDedicated;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;
using ZamboniSynth;

// The relay's observers (docs/netcode-research/observer-spec.md, section 5): the token and TICK
// test vectors, then relays on loopback. Two ZamboniSynth players play once with observers off
// and once with an observer that joins before the start, never says Ready until after it, and is
// killed halfway; a second observer joins late. The observers get every round the tick log
// holds; the players get the same inputs, roster and timing as without them.
internal static class ObserverRelayTests
{
    private const string Key = "test-key";
    private const ulong Game = 42;
    private static int _failures;

    private static void Check(bool ok, string what)
    {
        if (!ok) { _failures++; Console.WriteLine("FAIL " + what); }
        else Console.WriteLine("ok   " + what);
    }

    // Polls (running each first) until the condition holds or the time is up: a fixed sleep
    // before a check failed when the machine was busy.
    private static bool Until(Func<bool> condition, Action? each = null, int timeoutMs = 5000, int pollMs = 20)
    {
        var clock = Stopwatch.StartNew();
        while (true)
        {
            each?.Invoke();
            if (condition()) return true;
            if (clock.ElapsedMilliseconds > timeoutMs) return false;
            Thread.Sleep(pollMs);
        }
    }

    private static int Main()
    {
        Vectors();
        var baseline = Run(observers: false, clientPort: 41000);
        var observed = Run(observers: true, clientPort: 41100);
        Compare(baseline, observed);
        LobbyAndLimits();
        DelayAndLive();
        Snapshots();
        Console.WriteLine(_failures == 0 ? "all passed" : $"{_failures} failed");
        return _failures == 0 ? 0 : 1;
    }

    private static void Vectors()
    {
        Check(ObserverToken.Mac(Key, 42, 1900000000, "@Observer1") == "cce8e2818def94c061161900bf40dd46", "token vector: mac");
        var token = ObserverToken.Make(Key, 42, 1900000000, "@Observer1");
        Check(token == "42:1900000000:cce8e2818def94c061161900bf40dd46:@Observer1", "token vector: token");
        Check(ObserverToken.Check(Key, token, 42, 1800000000, out var name) == null && name == "@Observer1", "a good token passes");
        Check(ObserverToken.Check(Key, token, 43, 1800000000, out _) == "wrong-game", "another game's token: wrong-game");
        Check(ObserverToken.Check(Key, token, 42, 1900000000, out _) == "expired", "at its expiry: expired");
        Check(ObserverToken.Check(Key, token.Replace("@Observer1", "@Observer2"), 42, 1800000000, out _) == "bad-token", "another name: bad-token");
        Check(ObserverToken.Check(Key, token.Replace(":42", ":43").Replace("42:", "43:"), 43, 1800000000, out _) == "bad-token", "another game id: bad-token");
        Check(ObserverToken.Check("other-key", token, 42, 1800000000, out _) == "bad-token", "another key: bad-token");
        Check(ObserverToken.Check(Key, "garbage", 42, 1800000000, out _) == "bad-token", "garbage: bad-token");

        var frame = ObserverStream.TickFrame(7, false, 2, [
            (0, new PlayerInputSubPacket(InputPayloadKind.Guaranteed, [0xAA, 0xBB])),
            (1, new PlayerInputSubPacket(InputPayloadKind.Empty, [])),
        ]);
        Check(Convert.ToHexString(frame) == "120000000107000000000202000202" + "00AABB01010000", "TICK vector: " + Convert.ToHexString(frame));
        Check(Convert.ToHexString(ObserverStream.LiveFrame(7)) == "050000000207000000", "LIVE vector");
        var revoke = ManagedCommand.Parse("""{"cmd":"revoke","name":"@Observer1"}""");
        Check(revoke.Kind == ManagedCommandKind.Revoke && revoke.Name == "@Observer1" &&
              ManagedCommand.Parse("""{"cmd":"revoke"}""").Kind == ManagedCommandKind.Invalid &&
              ManagedEvent.Revoked("@Observer1") == """{"ev":"revoked","name":"@Observer1"}""",
              "managed revoke command and its reply (C11)");
        Check(Convert.ToHexString(ObserverStream.LobbyFrame(7, 1, [0xAA, 0xBB])) == "0A00000003070000000102" + "00AABB", "LOBBY vector");

        // C3b payload: the header before "gamedata" goes, from the first fragment and as many
        // bytes from each later one; a message ends with a fragment shorter than a full one.
        byte[] Bytes(string ascii, params byte[] tail) => Encoding.ASCII.GetBytes(ascii).Concat(tail).ToArray();
        var head = new byte[] { 0x6F, 0x73, 0x64, 0x6B, 0, 0, 0, 1, 0, 0, 0, 0x20 };
        var whole = new LobbyAssembler(0).Add(1, head.Concat(Bytes("gamedata", 2, 9)).ToArray());
        Check(whole.Count == 1 && Encoding.ASCII.GetString(whole[0], 0, 8) == "gamedata" && whole[0].Length == 10,
              "LOBBY payload: one fragment, header stripped");
        var asm = new LobbyAssembler(24);
        var first = asm.Add(1, head.Concat(Bytes("gamedata", 2, 1, 2, 3)).ToArray());   // 24 bytes: full
        Check(first.Count == 0, "a full fragment leaves its message open");
        var last = asm.Add(1, head.Concat(new byte[] { 4, 5 }).ToArray());
        Check(last.Count == 1 && Convert.ToHexString(last[0]) == Convert.ToHexString(Bytes("gamedata", 2, 1, 2, 3, 4, 5)),
              "a short fragment ends it; its header goes too: " + (last.Count == 1 ? Convert.ToHexString(last[0]) : "none"));
        var stray = new LobbyAssembler(0).Add(2, [1, 2, 3]);
        Check(stray.Count == 1 && stray[0].Length == 3, "a fragment with no message goes out as it came");
    }

    private sealed record Result(List<SynthClient> Players, List<Frame>? Early, List<Frame>? Late, List<JsonElement> TickLog, long KillAtTick,
                                 bool StartedWithoutObserver, uint ObserverMask, int ObserverRosters, bool ObserverReadyEarly, bool ObserverReadyLate);

    private sealed record Frame(uint N, bool CatchUp, byte Rv, List<(byte Slot, byte Kind, byte[] P)> Entries);

    private static Result Run(bool observers, int clientPort)
    {
        Console.WriteLine($"-- relay, observers {(observers ? "on" : "off")}");
        var dir = Path.Combine(Path.GetTempPath(), "rinkside-observer-test-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("NHL_DEDICATED_TICKLOG", dir);
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", observers ? Key : null);
        int port = FreePort();
        // As under Blaze: players are let in by reservation, which every loopback address shares.
        var relay = new Dedicated(30, 4, port, standalone: false, gameId: Game);
        relay.PlayerLeavingAction += _ => { };
        relay.AddJoiningPlayer(0, "127.0.0.1");
        relay.AddJoiningPlayer(1, "127.0.0.1");
        var stopped = new ManualResetEventSlim();
        relay.Stopped += _ => stopped.Set();
        relay.Start();
        var server = new IPEndPoint(IPAddress.Loopback, port);
        var clock = Stopwatch.StartNew();
        var players = Enumerable.Range(0, 2).Select(k => new SynthClient(0, k, 2, server, clientPort + k, clock, false) { CombinedLog = new() }).ToList();

        Stream? early = null;
        RawGame? earlyGame = null;
        if (observers)
        {
            // Refused hellos first: each gets NO and a close.
            Check(Hello(port, "RSOBS 1 " + ObserverToken.Make("other-key", Game, Unix() + 600, "@Observer1")) == "NO bad-token", "a token of another key is refused");
            Check(Hello(port, "RSOBS 1 " + ObserverToken.Make(Key, Game + 1, Unix() + 600, "@Observer1")) == "NO wrong-game", "another game's token is refused");
            Check(Hello(port, "RSOBS 1 " + ObserverToken.Make(Key, Game, Unix() - 1, "@Observer1")) == "NO expired", "an expired token is refused");
            Check(Hello(port, "HELLO") == "NO bad-token", "a malformed hello is refused");
            early = Open(port, "@Observer1", out var answer);
            Check(answer == "OK", "a good token gets OK");
            // Its game connects before the players, while their reservations wait: it must not take one.
            earlyGame = new RawGame(IPAddress.Parse("127.0.0.4"), server);
            earlyGame.Connect();
            Check(Until(() => earlyGame.Accepted, earlyGame.Pump), "the observer's game is accepted from the observer's address");
        }

        // Play: the players join, get ready and send inputs at 30 Hz for 6 s of match.
        Stream? late = null;
        Thread? lateReader = null;
        List<Frame>? earlyFrames = observers ? new() : null, lateFrames = null;
        Thread? earlyReader = early is null ? null : Reader(early, earlyFrames!);
        long startedAt = -1, killAt = -1;
        bool startedWithoutObserver = false, readyEarly = false;
        double deadline = clock.Elapsed.TotalMilliseconds;
        while (startedAt < 0 ? clock.ElapsedMilliseconds < 20000 : clock.ElapsedMilliseconds - startedAt < 6000)
        {
            foreach (var p in players) p.Step();
            earlyGame?.Pump();
            long now = clock.ElapsedMilliseconds;
            if (startedAt < 0 && players.All(p => p.MatchStarted))
            {
                startedAt = now;
                startedWithoutObserver = earlyGame is null || !earlyGame.ReadySent;
                readyEarly = earlyGame?.MatchStarted ?? false;
                earlyGame?.Ready();
            }
            if (observers && startedAt >= 0 && late is null && now - startedAt > 2000)
            {
                late = Open(port, "@Observer2", out var answer);
                Check(answer == "OK", "a second observer joins late");
                lateFrames = new();
                lateReader = Reader(late, lateFrames);
                // Its game also sends an input and a lobby message: acknowledged, never forwarded.
                earlyGame!.Send(new PlayerInputSubPacket(InputPayloadKind.Guaranteed, [9, 9, 9]));
                earlyGame.Send(LobbyMessage([7, 7]));
            }
            if (observers && startedAt >= 0 && killAt < 0 && now - startedAt > 3000)
            {
                // Killed: no disconnect, its stream and its game's socket just go.
                killAt = earlyFrames!.Count > 0 ? earlyFrames[^1].N : 0;
                early!.Close();
                earlyGame!.Close();
            }
            deadline += 1000.0 / 30;
            if (clock.Elapsed.TotalMilliseconds > deadline) deadline = clock.Elapsed.TotalMilliseconds;
            while (deadline - clock.Elapsed.TotalMilliseconds > 16) Thread.Sleep(1);
            while (clock.Elapsed.TotalMilliseconds < deadline) Thread.SpinWait(50);
        }
        Check(startedAt >= 0, "the players' match started");
        foreach (var p in players) p.Close();
        relay.Stop();
        Check(stopped.Wait(5000), "the relay stops");
        earlyReader?.Join(2000);
        lateReader?.Join(3000);
        late?.Close();

        var tickLog = WaitForEnd(Directory.GetFiles(dir, $"tick-{Game}-*.jsonl").Single());
        Environment.SetEnvironmentVariable("NHL_DEDICATED_TICKLOG", null);
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", null);
        Directory.Delete(dir, true);
        return new Result(players, earlyFrames, lateFrames, tickLog, killAt, startedWithoutObserver,
            earlyGame?.Mask ?? 0, earlyGame?.Rosters ?? 0, readyEarly, earlyGame?.MatchStarted ?? false);
    }

    private static void Compare(Result baseline, Result observed)
    {
        var ticks = observed.TickLog.Where(l => l.GetProperty("k").GetString() == "tick").Select(FromLog).ToList();
        string Text(Frame f) => $"{f.N}/{f.CatchUp}/{f.Rv}/" + string.Join(",", f.Entries.Select(e => $"{e.Slot}:{e.Kind}:{Convert.ToHexString(e.P)}"));
        Check(ticks.Count > 100, $"the tick log has the match ({ticks.Count} rounds)");
        Check(observed.Early!.Count > 30 && observed.Early.Select(Text).SequenceEqual(ticks.Take(observed.Early.Count).Select(Text)),
              $"the observer's TICK frames are the tick log's rounds, in order, until it was killed ({observed.Early.Count})");
        Check(observed.Late!.Count == ticks.Count && observed.Late.Select(Text).SequenceEqual(ticks.Select(Text)),
              $"a late observer gets every round from the first, then live ({observed.Late.Count}/{ticks.Count})");
        Check(ticks.All(t => t.Entries.Count == 2 && t.Entries[0].Slot == 0 && t.Entries[1].Slot == 1), "every frame has both players, in slot order");
        Check(observed.StartedWithoutObserver, "the match started while the observer was not ready");
        Check(!observed.ObserverReadyEarly && observed.ObserverReadyLate, "the observer's game is told to start only after it is ready");
        Check(observed.ObserverMask == 0b11 && observed.ObserverRosters >= 1, $"the observer hears the players' roster (mask {observed.ObserverMask:X})");

        var kinds = observed.TickLog.Select(l => l.GetProperty("k").GetString()).ToList();
        var obsLines = observed.TickLog.Where(l => l.GetProperty("k").GetString() == "observer").Select(l => l.GetProperty("ev").GetString() + ":" + l.GetProperty("name").GetString()).ToList();
        Check(obsLines.Contains("join:@Observer1") && obsLines.Contains("connect:@Observer1") && obsLines.Contains("leave:@Observer1") && obsLines.Contains("join:@Observer2"),
              "tick log: observer join, connect and leave lines (" + string.Join(" ", obsLines) + ")");
        Check(kinds.Count(k => k == "join") == 2, "tick log: two players joined, the observer never did");
        Check(observed.TickLog.Where(l => l.GetProperty("k").GetString() == "roster").All(l => l.GetProperty("mask").GetUInt32() <= 0b11),
              "tick log: the roster mask never names a third slot");

        foreach (var (b, o) in baseline.Players.Zip(observed.Players))
        {
            Check(o.CombinedLog!.All(OneEntry) && b.CombinedLog!.All(OneEntry), $"slot {o.Slot}: every CombinedInputs holds one entry (the other player)");
            Check(o.RosterUpdates == b.RosterUpdates, $"slot {o.Slot}: as many roster updates as without observers ({o.RosterUpdates})");
            var bg = Guaranteed(b.CombinedLog!);
            var og = Guaranteed(o.CombinedLog!);
            int common = Math.Min(bg.Count, og.Count);
            Check(common > 20 && bg.Take(common).SequenceEqual(og.Take(common)) && Math.Abs(bg.Count - og.Count) <= 5,
                  $"slot {o.Slot}: the same records as without observers ({og.Count} vs {bg.Count})");
            var other = (byte)(1 - o.Slot);
            var fromLog = ticks.SelectMany(t => t.Entries.Where(e => e.Slot == other && e.Kind == 2).Select(e => Convert.ToHexString(e.P))).ToList();
            Check(fromLog.Take(og.Count).SequenceEqual(og) && fromLog.Count - og.Count <= 3, $"slot {o.Slot}: its records are the tick log's");
            // The two runs are seconds apart: a busy machine moves both, so the margins grow with the baseline.
            double bp = Pct(b.TickIntervalsMs, 0.5), op = Pct(o.TickIntervalsMs, 0.5);
            double bMax = b.TickIntervalsMs.Max(), oMax = o.TickIntervalsMs.Max();
            Check(Math.Abs(bp - op) < Math.Max(3, bp * 0.15) && oMax < Math.Max(250, bMax * 2),
                  $"slot {o.Slot}: tick timing as without observers (p50 {op:F1} vs {bp:F1} ms, max {oMax:F0} vs {bMax:F0} ms)");
        }
        // After the kill: rounds every tick on, no gap.
        var after = ticks.Where(t => t.N > observed.KillAtTick).Select(t => t.N).ToList();
        Check(after.Count > 50 && after.Zip(after.Skip(1)).All(p => p.Second - p.First <= 2), $"killing the observer changes nothing for the players ({after.Count} rounds after)");
    }

    // A relay with observers on, driven by raw games: the lobby replay, what an observer sends,
    // and the limit of four.
    private static void LobbyAndLimits()
    {
        Console.WriteLine("-- lobby replay and limits");
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", Key);
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_MAX", "4");
        int port = FreePort();
        var relay = new Dedicated(30, 4, port, standalone: true, gameId: Game);
        relay.Start();
        var server = new IPEndPoint(IPAddress.Loopback, port);
        var a = new RawGame(IPAddress.Parse("127.0.0.1"), server);
        var b = new RawGame(IPAddress.Parse("127.0.0.2"), server);
        void PumpAll() { foreach (var g in new[] { a, b }) g.Pump(); }
        a.Connect();
        Until(() => a.Accepted, PumpAll);
        b.Connect();
        Until(() => b.Accepted && a.Rosters == 2, PumpAll);
        a.Send(LobbyMessage([0xAB, 0xCD]));
        Until(() => b.Lobby.Contains("ABCD"), PumpAll);
        var stream = Open(port, "@Observer1", out _, IPAddress.Parse("127.0.0.4"));
        var obs = new RawGame(IPAddress.Parse("127.0.0.4"), server);
        obs.Connect();
        void PumpWithObserver() { PumpAll(); obs.Pump(); }
        Until(() => obs.Accepted, PumpWithObserver);
        Check(obs.Accepted && obs.Lobby.Count == 0, "no lobby before the observer's game sends one (its streams may not be up)");
        b.Send(LobbyMessage([0xEF]));
        obs.Send(LobbyMessage([0x11]));
        Until(() => obs.Lobby.Count >= 2, PumpWithObserver);
        Check(obs.Lobby.SequenceEqual(["ABCD", "EF"]), "then the lobby so far, in order (" + string.Join(",", obs.Lobby) + ")");
        a.Send(LobbyMessage([0x22]));
        Until(() => obs.Lobby.Count >= 3, PumpWithObserver);
        Check(obs.Lobby.SequenceEqual(["ABCD", "EF", "22"]), "and each new one (" + string.Join(",", obs.Lobby) + ")");
        Check(Until(() => obs.Mask == 0b11, PumpWithObserver), "the observer's roster is the players'");
        Check(!a.Lobby.Contains("11") && !b.Lobby.Contains("11") && a.Rosters == 2 && b.Rosters == 1, "nothing from the observer reaches a player");
        var more = Enumerable.Range(2, 3).Select(k => Open(port, "@Observer" + k, out var ok) is var s && ok == "OK" ? s : null).ToList();
        Check(more.All(s => s is not null), "four observers at once");
        Check(Hello(port, "RSOBS 1 " + ObserverToken.Make(Key, Game, Unix() + 600, "@Observer5")) == "NO full", "a fifth is refused: full");
        // A byte after the hello ends that observer's stream; a new one then fits.
        stream.WriteByte(1);
        // Its stream ends, then its place is free. Hellos are rate limited: poll slowly.
        try { stream.ReadTimeout = 5000; var sink = new byte[4096]; while (stream.Read(sink) > 0) { } }
        catch (IOException) { }
        var sixth = "";
        Until(() => Open(port, "@Observer6", out sixth) is not null && sixth == "OK", timeoutMs: 3000, pollMs: 300);
        Check(sixth == "OK", "a byte after the hello drops that observer");
        relay.Stop();
        foreach (var g in new[] { a, b, obs }) g.Close();
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", null);
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_MAX", null);
    }

    // The stream alone, fed by hand: a frame goes out only once the delay has passed, a joiner
    // gets every frame so far, LIVE names the newest frame it may have, and at the stop what is
    // still held goes out at once.
    private static void DelayAndLive()
    {
        Console.WriteLine("-- LIVE, order, spill");
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", Key);
        int port = FreePort();
        var clock = Stopwatch.StartNew();
        var stream = ObserverStream.Open(IPAddress.Loopback, port, Game, clock, null, "")!;
        stream.Start();
        PlayerInputSubPacket Input(byte b) => new(InputPayloadKind.Guaranteed, [b]);
        for (uint n = 1; n <= 3; n++) stream.Tick(n, false, 1, [(0, Input((byte)n))]);
        stream.Lobby(3, 1, [0xEE]);
        var tcp = Open(port, "@Observer1", out var answer);
        Check(answer == "OK", "OK");
        var got = Collect(tcp, clock);
        int Ticks() { lock (got) return got.Count(f => f.Type == ObserverStream.TickType); }
        Until(() => Ticks() >= 3);
        stream.Tick(4, false, 1, [(0, Input(4))]);
        stream.Kick();
        Until(() => Ticks() >= 4);
        lock (got)
        {
            Check(got.Where(f => f.Type == ObserverStream.TickType).Select(f => f.N).SequenceEqual([1u, 2u, 3u, 4u]),
                  "a joiner gets every frame so far, then each new one: " + string.Join(",", got.Select(f => $"{f.Type}:{f.N}")));
            Check(got.Count > 0 && got[0].Type == ObserverStream.LiveType && got[0].N == 3,
                  "LIVE first: how far the joiner must fast-forward (3)");
            Check(string.Join(",", got.Where(f => f.Type != ObserverStream.LiveType).Select(f => $"{f.Type}:{f.N}")) == "1:1,1:2,1:3,3:3,1:4",
                  "a lobby message forwarded in the match follows its round's TICK (C3b)");
        }
        stream.Tick(5, false, 1, [(0, Input(5))]);
        stream.Close();
        Check(Until(() => { lock (got) return got.Any(f => f.Type == ObserverStream.TickType && f.N == 5); }), "at the stop what is left still goes out");

        // Past the memory cap (32 MB) the oldest blocks go to the spill file; a late joiner still
        // gets the whole match, read back in order.
        port = FreePort();
        var big = ObserverStream.Open(IPAddress.Loopback, port, Game + 7, clock, null, "")!;
        big.Start();
        var payload = new byte[60000];
        for (uint n = 1; n <= 700; n++)
        {
            payload[0] = (byte)n;
            big.Tick(n, false, 1, [(0, new PlayerInputSubPacket(InputPayloadKind.Guaranteed, payload))]);
        }
        var late = Open(port, "@Observer9", out var lateAnswer, game: Game + 7);
        var lateGot = Collect(late, clock);
        for (int i = 0; i < 100; i++)
        {
            lock (lateGot) if (lateGot.Count(f => f.Type == ObserverStream.TickType) >= 700) break;
            Thread.Sleep(100);
        }
        lock (lateGot)
            Check(lateAnswer == "OK" && lateGot.Where(f => f.Type == ObserverStream.TickType).Select(f => f.N).SequenceEqual(Enumerable.Range(1, 700).Select(i => (uint)i)),
                  $"42 MB of match, partly spilled to disk, reaches a late joiner whole and in order ({lateGot.Count(f => f.Type == ObserverStream.TickType)}/700)");
        big.Close();

        // C8: Blaze takes a spectator out; its stream ends and its token opens no other.
        port = FreePort();
        var again = ObserverStream.Open(IPAddress.Loopback, port, Game, clock, null, "")!;
        again.Start();
        var watched = Open(port, "@Observer2", out var ok2);
        ObserverStream.Revoke(Game, "@Observer2");
        Thread.Sleep(300);
        int eof;
        try { watched.ReadTimeout = 2000; var sink = new byte[64]; while ((eof = watched.Read(sink)) > 0) { } }
        catch (IOException) { eof = 0; }
        Check(ok2 == "OK" && eof == 0, "a revoked observer's stream ends");
        Open(port, "@Observer2", out var reopen);
        Check(reopen == "NO expired", "and its token is refused after (" + reopen + ")");
        again.Close();
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", null);
    }

    // Faceoff checkpoints (docs/spectating-live-join.md section 4): only a player's address may
    // send one; the first for each faceoff joins the log at the next tick, and a joiner gets the
    // newest before anything else.
    private static void Snapshots()
    {
        Console.WriteLine("-- faceoff checkpoints");
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", Key);
        int port = FreePort();
        var clock = Stopwatch.StartNew();
        var stream = ObserverStream.Open(IPAddress.Loopback, port, Game, clock, null, "")!;
        stream.IsPlayer = a => a.Equals(IPAddress.Parse("127.0.0.2"));
        stream.Start();
        PlayerInputSubPacket Input(byte b) => new(InputPayloadKind.Guaranteed, [b]);
        Check(SendSnap(port, "127.0.0.3", 10) == "NO not-a-player", "a checkpoint from an address no player has is refused");
        Check(SendSnap(port, "127.0.0.2", 10) == "OK", "a player's checkpoint is taken");
        stream.Tick(1, false, 1, [(0, Input(1))]);
        stream.Kick();
        SendSnap(port, "127.0.0.2", 10);   // the other player's copy of that faceoff
        SendSnap(port, "127.0.0.2", 40);
        stream.Tick(2, false, 1, [(0, Input(2))]);
        stream.Kick();
        var got = Collect(Open(port, "@Observer1", out var answer), clock);
        Until(() => { lock (got) return got.Count(f => f.Type != ObserverStream.LiveType) >= 5; });
        lock (got)
            Check(answer == "OK" && string.Join(",", got.Where(f => f.Type != ObserverStream.LiveType).Select(f => $"{f.Type}:{f.N}")) == "4:40,1:1,4:10,1:2,4:40",
                  "the newest checkpoint first, then the log with one per faceoff: " + string.Join(",", got.Select(f => $"{f.Type}:{f.N}")));
        stream.Close();
        Environment.SetEnvironmentVariable("NHL_DEDICATED_OBSERVER_KEY", null);
    }

    // A player's game sending a checkpoint for record x (only the head matters to the relay).
    private static string SendSnap(int port, string from, uint x)
    {
        using var tcp = new TcpClient(new IPEndPoint(IPAddress.Parse(from), 0));
        tcp.Connect(IPAddress.Loopback, port);
        var stream = tcp.GetStream();
        var checkpoint = new byte[100];
        "RSC1"u8.CopyTo(checkpoint);
        BinaryPrimitives.WriteUInt32LittleEndian(checkpoint.AsSpan(4), 2);
        BinaryPrimitives.WriteUInt32LittleEndian(checkpoint.AsSpan(8), x);
        var head = new byte[4];
        BinaryPrimitives.WriteUInt32LittleEndian(head, (uint)checkpoint.Length);
        stream.Write(Encoding.ASCII.GetBytes("RSC1 1\n"));
        stream.Write(head);
        stream.Write(checkpoint);
        stream.ReadTimeout = 3000;
        return ReadLine(stream);
    }

    // Every frame a stream sends: its type, its tick (a SNAP: its faceoff's record) and when it came.
    private static List<(byte Type, uint N, long Ms)> Collect(Stream tcp, Stopwatch clock)
    {
        var got = new List<(byte Type, uint N, long Ms)>();
        new Thread(() =>
        {
            try
            {
                var head = new byte[4];
                while (true)
                {
                    tcp.ReadExactly(head);
                    var body = new byte[BinaryPrimitives.ReadUInt32LittleEndian(head)];
                    tcp.ReadExactly(body);
                    lock (got) got.Add((body[0], BinaryPrimitives.ReadUInt32LittleEndian(body.AsSpan(body[0] == ObserverStream.SnapType ? 9 : 1)), clock.ElapsedMilliseconds));
                }
            }
            catch (Exception) { }
        }) { IsBackground = true }.Start();
        return got;
    }

    private static bool OneEntry(byte[] combined) => combined.Length >= 3 && combined[2] >> 4 == 0 && (combined[2] & 0xF) is >= 1 and <= 4;

    private static List<string> Guaranteed(List<byte[]> combined) =>
        combined.Where(c => (c[2] & 0xF) == 2).Select(c => Convert.ToHexString(c, 3, c.Length - 3)).ToList();

    private static double Pct(List<double> values, double p)
    {
        var sorted = values.Order().ToList();
        return sorted[Math.Max(0, (int)Math.Ceiling(p * sorted.Count) - 1)];
    }

    private static Frame FromLog(JsonElement l) => new(l.GetProperty("n").GetUInt32(), l.GetProperty("cu").GetInt32() == 1, l.GetProperty("rv").GetByte(),
        l.GetProperty("e").EnumerateArray().Select(e => (e.GetProperty("s").GetByte(), e.GetProperty("k").GetByte(), Convert.FromBase64String(e.GetProperty("p").GetString()!))).ToList());

    private static LobbyMessageSubPacket LobbyMessage(byte[] bytes)
    {
        var lobby = new LobbyMessageSubPacket();
        lobby.Decode(bytes);
        return lobby;
    }

    private static long Unix() => DateTimeOffset.UtcNow.ToUnixTimeSeconds();

    // The relay's UDP port is also its observer TCP port, so both must be free: a UDP-only
    // probe sometimes picked a port an earlier test's TCP connection still held.
    private static int FreePort()
    {
        while (true)
        {
            var tcp = new TcpListener(IPAddress.Any, 0);
            tcp.Start();
            int port = ((IPEndPoint)tcp.LocalEndpoint).Port;
            try
            {
                new UdpClient(new IPEndPoint(IPAddress.Any, port)).Close();
                return port;
            }
            catch (SocketException) { }
            finally { tcp.Stop(); }
        }
    }

    private static string Hello(int port, string line)
    {
        using var tcp = new TcpClient(new IPEndPoint(IPAddress.Parse("127.0.0.5"), 0));
        tcp.Connect(IPAddress.Loopback, port);
        var stream = tcp.GetStream();
        stream.Write(Encoding.ASCII.GetBytes(line + "\n"));
        stream.ReadTimeout = 3000;
        return ReadLine(stream);
    }

    private static Stream Open(int port, string name, out string answer, IPAddress? from = null, ulong game = Game)
    {
        var tcp = new TcpClient(new IPEndPoint(from ?? IPAddress.Parse("127.0.0.4"), 0));
        tcp.Connect(IPAddress.Loopback, port);
        var stream = tcp.GetStream();
        stream.Write(Encoding.ASCII.GetBytes($"RSOBS 1 {ObserverToken.Make(Key, game, Unix() + 600, name)}\n"));
        stream.ReadTimeout = 3000;
        answer = ReadLine(stream);
        stream.ReadTimeout = Timeout.Infinite;
        return stream;
    }

    private static string ReadLine(Stream stream)
    {
        var line = new StringBuilder();
        try
        {
            int c;
            while ((c = stream.ReadByte()) >= 0 && c != '\n') line.Append((char)c);
        }
        catch (IOException) { }
        return line.ToString();
    }

    private static Thread Reader(Stream stream, List<Frame> frames)
    {
        var thread = new Thread(() =>
        {
            try
            {
                var head = new byte[4];
                while (true)
                {
                    stream.ReadExactly(head);
                    var body = new byte[BinaryPrimitives.ReadUInt32LittleEndian(head)];
                    stream.ReadExactly(body);
                    if (body[0] != ObserverStream.TickType) continue;
                    var entries = new List<(byte, byte, byte[])>();
                    int at = 8;
                    for (int i = 0; i < body[7]; i++)
                    {
                        int len = BinaryPrimitives.ReadUInt16LittleEndian(body.AsSpan(at + 2));
                        entries.Add((body[at], body[at + 1], body[(at + 4)..(at + 4 + len)]));
                        at += 4 + len;
                    }
                    lock (frames) frames.Add(new Frame(BinaryPrimitives.ReadUInt32LittleEndian(body.AsSpan(1)), (body[5] & 1) != 0, body[6], entries));
                }
            }
            catch (Exception) { }
        }) { IsBackground = true };
        thread.Start();
        return thread;
    }

    private static List<JsonElement> WaitForEnd(string path)
    {
        for (int i = 0; i < 50; i++)
        {
            try
            {
                var lines = File.ReadAllLines(path).Select(l => JsonDocument.Parse(l).RootElement).ToList();
                if (lines.Count > 0 && lines[^1].GetProperty("k").GetString() == "end") return lines;
            }
            catch (IOException) { }
            Thread.Sleep(100);
        }
        throw new Exception("tick log never ended: " + path);
    }

    // A game's DirtySDK connection reduced to what these tests need: connect, send reliably,
    // and note what the relay sends (one sub-packet per packet, the kind in the last byte).
    private sealed class RawGame
    {
        private readonly UdpClient _udp;
        private readonly IPEndPoint _server;
        private uint _seq = 256;
        private readonly HashSet<uint> _seen = new();
        public bool Accepted, ReadySent, MatchStarted;
        public uint Mask;
        public int Rosters;
        public List<string> Lobby { get; } = new();

        public RawGame(IPAddress from, IPEndPoint server)
        {
            _udp = new UdpClient(new IPEndPoint(from, 0));
            _server = server;
        }

        public void Connect() => Raw(PacketEncoder.Encode(new ConnectPacket(1).ToPacket()));

        public void Ready()
        {
            ReadySent = true;
            Send(new ReadinessSubPacket(true));
        }

        public void Send(ISubPacket sub) =>
            Raw(PacketEncoder.Encode(new Packet { Header = new PacketHeader(0, 0, _seq++, ReliableConnection.SequenceMax), SubPackets = [sub] }));

        private void Raw(byte[] bytes)
        {
            try { _udp.Send(bytes, bytes.Length, _server); } catch (Exception) { }
        }

        public void Close() => _udp.Close();

        public void Pump()
        {
            try
            {
                while (_udp.Available > 0)
                {
                    var any = new IPEndPoint(IPAddress.Any, 0);
                    var data = _udp.Receive(ref any);
                    var header = PacketHeader.FromRaw(BinaryPrimitives.ReadUInt32BigEndian(data), BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(4)));
                    if (header.IsSignalPacket)
                    {
                        if (header.SignalType == SignalType.ConnectionAccept) Accepted = true;
                        continue;
                    }
                    if (!header.IsReliablePacket || !_seen.Add(header.SequenceNumber)) continue;
                    switch ((SubPacketType)(data[^1] & ~SyncBlock.SyncFlag))
                    {
                        case SubPacketType.RosterUpdate:
                            Mask = BinaryPrimitives.ReadUInt32BigEndian(data.AsSpan(9));
                            Rosters++;
                            break;
                        case SubPacketType.Readiness when data[8] != 0:
                            MatchStarted = true;
                            break;
                        case SubPacketType.LobbyMessage:
                            Lobby.Add(Convert.ToHexString(data, 8, data.Length - 9));
                            break;
                    }
                }
            }
            catch (Exception) { }
        }
    }
}
