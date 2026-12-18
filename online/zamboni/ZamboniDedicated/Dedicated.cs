using System.Collections.Concurrent;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using NLog;
using ZamboniDedicated.Protocol;
using ZamboniDedicated.Protocol.Packets;
using ZamboniDedicated.Protocol.Packets.Signaling;
using ZamboniDedicated.Protocol.Packets.SubPackets;
using ZamboniDedicated.Telemetry;

namespace ZamboniDedicated;

public sealed class Dedicated
{
    private static readonly Logger Logger = LogManager.GetCurrentClassLogger();

    private Thread? _mainThread;
    private Thread? _networkThread;
    private readonly UdpClient _serverUdpClient;
    private readonly Player?[] _players;
    private readonly Roster _roster;

    private readonly bool _standalone;
    // Slots the matchmaker reserved, by the player's address. Players behind one
    // router share an address, so each address holds a queue of slots.
    private readonly Dictionary<string, Queue<byte>> _joiningPlayers = new();
    public event Action<byte>? PlayerLeavingAction;
    // Play began: the first sync record of the match came in (the games record only while the
    // clock runs, so not while loading or during the intro). The Blaze server times forfeits from it.
    public event Action? PlayStarted;
    private bool _playStarted;
    // A Versus match one of its two players left (RemovePlayer): no more ticks or roster updates.
    private bool _headToHeadOver;

    private readonly ConcurrentQueue<(IPEndPoint Sender, Packet Packet, double ReceivedMs)> _incomingPacketQueue = new();
    // Vote kick (Online Team Play): slots the Blaze server's vote removed, taken on the tick
    // thread (only it changes _players). Relays in Blaze's process by game id; a managed relay
    // gets the node's stdin command.
    private readonly ConcurrentQueue<byte> _voteKicks = new();
    private static readonly ConcurrentDictionary<ulong, Dedicated> ByGame = new();
    private readonly ulong _gameId;
    public event Action<Dedicated>? Stopped;
    private readonly CancellationTokenSource _cts = new();
    private readonly Stopwatch _clock = new();
    private readonly double _tickPeriodMs;
    private double _nextTickDeadlineMs;
    private long _ticksRun;
    private long _catchUpTicks;

    private readonly int _maxClients;

    private const int SendConsecutiveEmptyTicksAmount = 4;
    private const int ServerShutdownAfterNConsecutiveEmptyTicks = 324000;
    private const int KeepaliveMs = 500;
    private const int SyncIntervalMs = 200;
    private const int StallKickMs = 5000;
    // Before the match starts (the lobby, loading into the match) a game can go quiet for a
    // while: loading a match blocks some copies for several seconds, longer on slow disks or
    // the first time under Proton. 5 s dropped those players while they loaded.
    private const int StallKickLoadingMs = 30000;

    // Lag kick, during the match only: a player whose connection can't keep up is dropped
    // so the others play on (a lagging player otherwise drags every copy into the game's
    // desync/resync loop until the whole lobby disconnects). Bad = the oldest packet we
    // sent them is still unacknowledged after LagKickUnackedMs (their acks ride on their
    // own packets, so this catches lag both ways). Bad for LagKickSustainMs in a row, or
    // silent for LagKickSilenceMs = kicked. (Ticks without their input are no measure:
    // healthy players send few inputs during stoppages.) Measured on the test rig: a
    // healthy connection stays under 50 ms, 80 ms + jitter with 1% loss about 230 ms.
    // The first seconds of a match stutter on some copies (first-time shader builds, the
    // arena and crowd streaming in). The sync vote still drops a player who falls out of step.
    private const int LagKickGraceMs = 30000;
    // A player's own grace starts when their game acknowledges the first packet sent after
    // the match started (a game still loading sends but doesn't acknowledge): one that took
    // longer to load was dropped as lagging 10 s in while it was still on the loading screen
    // (live, 2026-10-30). JoinSettleMs more after that; one that never gets there in
    // LoadLimitMs is dropped.
    private const int JoinSettleMs = 5000;
    private const int LoadLimitMs = 60000;
    private const int LagKickUnackedMs = 1000;
    // Lagging ends only below this (a connection hovering around LagKickUnackedMs would
    // otherwise restart LagKickSustainMs every few hundred ms and never be dropped).
    private const int LagRecoveredUnackedMs = 500;
    // A player whose packets still arrive but who stops acknowledging ours only slows their
    // own copy (the others never wait for them; the sync vote catches a copy that drifts).
    // 3 s dropped a player on a clean line with a minute left (unacked 1900 ms, silent
    // 34 ms; live, 2026-10-31), so only a long stretch counts.
    private const int LagKickSustainMs = 10000;
    // Silent this long = gone (the stall kick, StallKickMs, is the same).
    private const int LagKickSilenceMs = 5000;
    // Dropouts: a silence makes the lagger's game re-simulate the ticks it missed, and that
    // re-simulation does not always land on the same state (float differences). That used
    // to rewind the whole lobby, so 0.75 s of silence was a kick and two 0.5 s dropouts in
    // 90 s were too: a Wi-Fi blip dropped players all evening (live, 2026-10-30). The game no
    // longer rewinds the lobby with three players or more (online/client/netplay/sync_vote.cpp) and a
    // copy that really drifted is dropped by the sync vote, so only a connection that keeps
    // dropping out is kicked here: the DropoutKickCount-th silence of DropoutMs within
    // DropoutWindowMs.
    private const int HiccupLogMs = 300;
    private const int DropoutMs = 1500;
    private const int DropoutWindowMs = 90000;
    private const int DropoutKickCount = 4;
    // NHL_DEDICATED_LAGKICK=0 turns it off, =vote leaves only the sync vote (tests).
    private static readonly bool LagKickEnabled = Environment.GetEnvironmentVariable("NHL_DEDICATED_LAGKICK") != "0";
    private static readonly bool OnlySyncVote = Environment.GetEnvironmentVariable("NHL_DEDICATED_LAGKICK") == "vote";
    // Catch-up ticks: a player whose game got ahead of the relay (its inputs piled up here while
    // it stalled or its packets were held up) is sent one extra tick per tick, holding only that
    // player's next input, until the pile is down to CatchUpBacklog. NHL_DEDICATED_CATCHUP=0: off.
    private static readonly bool CatchUpEnabled = Environment.GetEnvironmentVariable("NHL_DEDICATED_CATCHUP") != "0";
    private const int CatchUpBacklog = 4;
    // Each player may cause at most CatchUpBurstMs of catch-up rounds at a stretch, earned back at
    // one round per CatchUpRefillTicks ticks. A real backlog fits: after a stall the game's queue
    // (about 62 inputs) drains in about 10 s (documentation/archive/netcode-research/l5-post-hold-silence.md). A
    // client that sends more than one input a tick to run every copy at double speed gets at most
    // a sixth more rounds, and its queue then grows until MaxPendingInputs kicks it.
    private const int CatchUpBurstMs = 20000;
    private const int CatchUpRefillTicks = 6;
    private readonly double _catchUpBurstRounds;
    // The game copies each entry of a CombinedInputs block into a 252-byte buffer (honest inputs
    // fit), and the block's framing has 4-bit kinds and 1-byte lengths.
    private const int MaxInputBytes = 252;
    // After a 4 s outage a game bursts about 600 inputs at the relay (its send clock has no floor
    // and it ignores a full send ring: documentation/archive/status-2026-11-29.md, known bugs), so the cap sits well above that.
    // At most 252 bytes each, it holds a player's queue to about 256 KB.
    private const int MaxPendingInputs = 1024;
    private long _tickErrors;
    private long _lastTickErrorLogMs = -5000;
    // Datagrams that did not decode, since the last stats line (ReceiveLoop, network thread).
    private long _undecodable;
    // NHL_DEDICATED_TICKCLOCK=1: ticks on TickClock (30.000 Hz, no back-to-back ticks after a
    // stall) from a thread above normal priority. Off: the Sleep loop below.
    private static readonly bool PreciseTickClock = Environment.GetEnvironmentVariable("NHL_DEDICATED_TICKCLOCK") == "1";
    private long _matchStartedMs = -1;
    private readonly LoadDeadline _loadDeadline = new();
    private readonly SyncVote _syncVote = new();

    private int _consecutiveEmptyTicks;

    // Telemetry (null: off, or no Blaze game) and the tick log (null: off or not sampled).
    private readonly RelayTelemetry? _telemetry;
    private readonly TickLog? _tickLog;
    private long _lobbyMessages;
    // Every log line of this relay's threads names its game and port.
    private readonly string _logScope;
    // Endpoints not in the game that share an address with a player (NoteStranger).
    private readonly HashSet<IPEndPoint> _strangers = new();

    // NHL_DEDICATED_LOBBY_GROUP=<bytes>: forward each sender's multi-fragment lobby message
    // whole (LobbyFragmentGrouper); the value is a full fragment's length, from D3's LOBBYFRAG lines.
    private readonly LobbyFragmentGrouper<LobbyMessageSubPacket>? _lobbyGrouper =
        int.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_LOBBY_GROUP"), out var full) && full > 0
            ? new LobbyFragmentGrouper<LobbyMessageSubPacket>(full) : null;

    // Observers (ObserverStream; documentation/archive/netcode-research/observer-spec.md, section 5): null unless
    // NHL_DEDICATED_OBSERVER_KEY is set. Never in _players: no slot, mask bit, vote or kick. An
    // observer joining late gets every lobby message forwarded before the match (from its writer
    // thread: ObserverStream.PreMatchLobby). Every use of an observer's connection, here or there,
    // holds lock (observer).
    private readonly ObserverStream? _observerStream;
    private readonly LobbyAssembler _lobbyAssembler =
        new(int.TryParse(Environment.GetEnvironmentVariable("NHL_DEDICATED_LOBBY_GROUP"), out var full) && full > 0 ? full : 0);
    private readonly HashSet<IPAddress> _observerAddresses = new();
    private const int ObserverSilenceMs = 30000;
    private const int ObserverPacketsPerSecond = 300;

    public Dedicated(int ticksPerSecond, int maxClients, int port, bool standalone, ulong gameId = 0)
    {
        _maxClients = maxClients;

        // NHL_DEDICATED_BIND=<ipv4>: answer from that address only (a second local test stack on
        // another loopback address: the games drop packets from any address but the server's).
        var bind = Environment.GetEnvironmentVariable("NHL_DEDICATED_BIND");
        var bindAddress = string.IsNullOrEmpty(bind) ? IPAddress.Any : IPAddress.Parse(bind);
        _serverUdpClient = string.IsNullOrEmpty(bind)
            ? new UdpClient(port)
            : new UdpClient(new IPEndPoint(bindAddress, port));
        _players = new Player[_maxClients];
        _roster = new Roster();

        _tickPeriodMs = 1000.0 / ticksPerSecond;
        _catchUpBurstRounds = CatchUpBurstMs / _tickPeriodMs;

        _standalone = standalone;

        _logScope = $"[game {gameId} port {port}] ";
        _gameId = gameId;
        if (gameId != 0) ByGame[gameId] = this;
        if (gameId != 0 && TelemetrySink.Enabled) _telemetry = new RelayTelemetry(gameId, _tickPeriodMs, TelemetrySink.Post);
        _syncVote.Changed = (slot, what) => _telemetry?.Event("syncvote", slot, what);
        _tickLog = TickLog.Open(gameId, port, maxClients, ticksPerSecond, _clock);
        _observerStream = ObserverStream.Open(bindAddress, port, gameId, _clock, _tickLog, _logScope);
        if (_observerStream is not null)
        {
            _observerStream.IsPlayer = address => Array.Exists(_players, p => p is not null && p.IpEndpoint.Address.Equals(address));
            _observerStream.PlayersAt = address =>
                string.Join("+", _players.Where(p => p is not null && p.IpEndpoint.Address.Equals(address)).Select(p => p!.ToString()));
            _observerStream.PlayerCount = () => _players.Count(p => p is not null);
            _observerStream.SlotsAt = address => _players.Count(p => p is not null && p.IpEndpoint.Address.Equals(address));
        }
    }

    public void Start()
    {
        _networkThread = new Thread(() => ReceiveLoop(_cts.Token)) { IsBackground = true, Name = "NetworkThread" };
        _networkThread.Start();
        _observerStream?.Start();

        _mainThread = new Thread(() => MainLoop(_cts.Token))
        {
            IsBackground = true, Name = "MainThread",
            Priority = PreciseTickClock ? ThreadPriority.AboveNormal : ThreadPriority.Normal
        };
        _mainThread.Start();
    }

    public void Stop()
    {
        if (_gameId != 0) ByGame.TryRemove(new KeyValuePair<ulong, Dedicated>(_gameId, this));
        _cts.Cancel();
    }

    // The players of a game voted this slot out: false when no relay of this process runs the game.
    public static bool KickByVote(ulong gameId, byte slot)
    {
        if (!ByGame.TryGetValue(gameId, out var relay)) return false;
        relay.KickByVote(slot);
        return true;
    }

    public void KickByVote(byte slot) => _voteKicks.Enqueue(slot);

    private void TakeVoteKicks()
    {
        while (_voteKicks.TryDequeue(out var slot))
        {
            var player = slot < _players.Length ? _players[slot] : null;
            if (player is null)
            {
                Logger.Info($"VOTEKICK slot {slot}: no player there");
                continue;
            }
            Logger.Warn($"VOTEKICK {player}: the other players voted them out");
            _telemetry?.Event("kick", player.Slot, "vote");
            player.ReliableConnection.SendSignalPacket(new DisconnectPacket());
            RemovePlayer(player, "vote kick");
        }
    }

    private void MainLoop(CancellationToken cancellationToken)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        if (PreciseTickClock)
        {
            TickClockLoop(cancellationToken);
            return;
        }

        _clock.Start();
        _nextTickDeadlineMs = _clock.Elapsed.TotalMilliseconds;

        Logger.Info("Server started!");

        while (!cancellationToken.IsCancellationRequested)
        {
            if (_clock.Elapsed.TotalMilliseconds >= _nextTickDeadlineMs)
            {
                // NLog builds an interpolated message even with Trace off.
                if (Logger.IsTraceEnabled) Logger.Trace($"ServerTick: {_ticksRun} Starts");
                Tick();
                _nextTickDeadlineMs += _tickPeriodMs;
                if (Logger.IsTraceEnabled) Logger.Trace($"ServerTick: {_ticksRun} Ends");
                _ticksRun++;
            }
            else
            {
                // Wake about 1 ms before the deadline, then in 1 ms steps: as late as the old
                // Sleep(1) loop, with a few wakes a tick instead of ~30.
                Thread.Sleep(Math.Max(1, (int)(_nextTickDeadlineMs - _clock.Elapsed.TotalMilliseconds) - 1));
            }
        }

        Cleanup();
    }

    private void TickClockLoop(CancellationToken cancellationToken)
    {
        _clock.Start();
        using var tickClock = new TickClock(_tickPeriodMs);
        int reanchors = 0;
        double worstLateMs = 0;
        long lastReanchorLogMs = 0;

        Logger.Info("Server started! (precise tick clock)");

        while (!cancellationToken.IsCancellationRequested)
        {
            var lateMs = tickClock.WaitNext();
            _nextTickDeadlineMs = _clock.Elapsed.TotalMilliseconds; // telemetry's input offset is measured against this
            if (lateMs > 0)
            {
                // Counted, not logged per event: logging here would delay the next tick too.
                reanchors++;
                worstLateMs = Math.Max(worstLateMs, lateMs);
            }
            if (reanchors > 0 && _clock.ElapsedMilliseconds - lastReanchorLogMs >= 5000)
            {
                Logger.Info($"ServerTick: {_ticksRun}: tick schedule re-anchored {reanchors} times in the last {(_clock.ElapsedMilliseconds - lastReanchorLogMs) / 1000} s, worst {worstLateMs:F1} ms late");
                reanchors = 0;
                worstLateMs = 0;
                lastReanchorLogMs = _clock.ElapsedMilliseconds;
            }
            if (Logger.IsTraceEnabled) Logger.Trace($"ServerTick: {_ticksRun} Starts");
            Tick();
            if (Logger.IsTraceEnabled) Logger.Trace($"ServerTick: {_ticksRun} Ends");
            _ticksRun++;
        }

        Cleanup();
    }

    private void Tick()
    {
        // Relays run inside the Blaze process: an exception leaving this thread would end every
        // match on the server. A failed tick is logged (at most every 5 s) and the next one runs.
        try
        {
            _telemetry?.Tick(_clock.Elapsed.TotalMilliseconds);
            ProcessIncomingPackets();
            TakeVoteKicks();
            BuildAndSendCombinedInputs();
            if (CatchUpEnabled) BuildAndSendCatchUpTick();
            KeepaliveConnections();
            if (_matchStartedMs < 0) CheckLoading();
            KeepObservers();
            CheckLaggingPlayers();
            CheckSyncVote();
            if (_lobbyGrouper is not null) ForwardLobbyFragments(_lobbyGrouper.Expire(_clock.ElapsedMilliseconds));
            LogConnectionStats();
            // One wake of the observers' fan-out for everything this tick added.
            _observerStream?.Kick();
        }
        catch (Exception ex)
        {
            _tickErrors++;
            long now = _clock.ElapsedMilliseconds;
            if (now - _lastTickErrorLogMs < 5000) return;
            Logger.Error(ex, $"ServerTick: {_ticksRun} failed ({_tickErrors} failed ticks since the last report)");
            _lastTickErrorLogMs = now;
            _tickErrors = 0;
        }
    }

    private void CheckLaggingPlayers()
    {
        if (!LagKickEnabled || OnlySyncVote || _matchStartedMs < 0) return;
        long now = _clock.ElapsedMilliseconds;
        foreach (var player in _players)
        {
            if (player is null) continue;
            var connection = player.ReliableConnection;
            long start = Math.Max(_matchStartedMs, player.JoinedMs);
            if (player.InMatchSinceMs < 0)
            {
                if (connection.HighestAcknowledged >= player.MatchStartSequence)
                {
                    player.InMatchSinceMs = now;
                    if (now - start > JoinSettleMs)
                        Logger.Info($"Player {player} reached the match {now - start} ms after it started");
                }
                else if (now - start >= LoadLimitMs)
                {
                    Kick(player, $"still not in the match {now - start} ms after it started");
                    continue;
                }
            }
            bool inGrace = player.InMatchSinceMs < 0 || now - start < LagKickGraceMs ||
                           now - player.InMatchSinceMs < JoinSettleMs;
            if (inGrace)
            {
                player.LagSinceMs = -1;
                continue;
            }

            long silence = now - connection.LastReceiveMs;
            long unacked = connection.OldestUnacknowledgedAgeMs;

            if (silence < HiccupLogMs)
            {
                if (player.SilenceLogged)
                    Logger.Info($"Player {player} is back after {player.LongestSilenceMs} ms of silence");
                player.SilenceLogged = false;
                player.DropoutCounted = false;
                player.LongestSilenceMs = 0;
            }
            else
            {
                player.LongestSilenceMs = Math.Max(player.LongestSilenceMs, silence);
                player.SilenceLogged = true;
                if (silence >= DropoutMs && !player.DropoutCounted)
                {
                    player.DropoutCounted = true;
                    player.DropoutsMs.RemoveAll(t => now - t > DropoutWindowMs);
                    player.DropoutsMs.Add(now);
                    Logger.Info($"Player {player} dropped out ({player.DropoutsMs.Count} in {DropoutWindowMs / 1000} s)");
                    if (player.DropoutsMs.Count >= DropoutKickCount)
                    {
                        Kick(player, $"{player.DropoutsMs.Count} dropouts in {DropoutWindowMs / 1000} s (silent {silence} ms)");
                        continue;
                    }
                }
            }
            bool lagging = unacked >= (player.LagSinceMs >= 0 ? LagRecoveredUnackedMs : LagKickUnackedMs);
            if (!lagging && silence < LagKickSilenceMs)
            {
                if (player.LagSinceMs >= 0) Logger.Info($"Player {player} recovered after {now - player.LagSinceMs} ms of lag");
                player.LagSinceMs = -1;
                continue;
            }

            if (player.LagSinceMs < 0)
            {
                player.LagSinceMs = now;
                Logger.Info($"Player {player} is lagging: unacked {unacked} ms, silent {silence} ms");
            }

            if (silence >= LagKickSilenceMs || now - player.LagSinceMs >= LagKickSustainMs)
                Kick(player, $"lagging for {now - player.LagSinceMs} ms (unacked {unacked} ms, silent {silence} ms)");
        }
    }

    // A player whose game stays out of step with everyone else's (SyncVote) is dropped: the
    // game no longer rewinds the whole lobby for it (online/client/netplay/sync_vote.cpp).
    private void CheckSyncVote()
    {
        if (!LagKickEnabled || _matchStartedMs < 0) return;
        var connected = _players.Where(p => p is not null).Select(p => p!.Slot).ToList();
        foreach (var (slot, why) in _syncVote.Judge(connected, _clock.ElapsedMilliseconds,
                     slot => _players.FirstOrDefault(p => p is not null && p.Slot == slot)?.ToString() ?? $"slot {slot}"))
        {
            var player = _players.FirstOrDefault(p => p is not null && p.Slot == slot);
            if (player is not null) Kick(player, why);
        }
    }

    private void Kick(Player player, string why)
    {
        Logger.Warn($"LAGKICK {player}: {why}. Dropping them so the others play on.");
        _telemetry?.Event("kick", player.Slot, why);
        player.ReliableConnection.SendSignalPacket(new DisconnectPacket());
        RemovePlayer(player, why);
    }

    private const int StatsIntervalMs = 5000;
    private const int StatsInfoIntervalMs = 30000;
    private long _lastStatsMs;
    private long _lastInfoStatsMs = -StatsInfoIntervalMs;

    // One line per player every few seconds (Debug; every 30 s at Info, which production
    // logs): what the lag kick looks at, and how much resending each connection needs.
    private void LogConnectionStats()
    {
        long now = _clock.ElapsedMilliseconds;
        if (now - _lastStatsMs < StatsIntervalMs) return;
        _lastStatsMs = now;
        var level = LogLevel.Debug;
        if (now - _lastInfoStatsMs >= StatsInfoIntervalMs)
        {
            _lastInfoStatsMs = now;
            level = LogLevel.Info;
        }
        long undecodable = Interlocked.Exchange(ref _undecodable, 0);
        if (undecodable > 0) Logger.Info($"NETSTATS {undecodable} undecodable datagrams in the last {StatsIntervalMs / 1000} s");
        foreach (var player in _players)
        {
            if (player is null) continue;
            var connection = player.ReliableConnection;
            Logger.Log(level, $"NETSTATS {player}: queued inputs {player.PendingInputCount}, starved ticks {player.StarvedTicks}, " +
                              $"unacked {connection.UnacknowledgedCount} (oldest {connection.OldestUnacknowledgedAgeMs} ms), " +
                              $"silent {now - connection.LastReceiveMs} ms, sent {connection.PacketsSent}, resend requests {connection.ResendRequests}, " +
                              $"inputs received {player.InputsReceived}, retransmits {connection.Retransmits}, duplicates {connection.Redundant}, " +
                              $"requests sent {connection.ResendRequestsSent}, " +
                              $"in ok/old/ahead {connection.IncomingAccepted}/{connection.IncomingOld}/{connection.IncomingAhead}, catch-up ticks {_catchUpTicks}");
            TakeCounters(player);
        }
    }

    // The counters since the last stats line go to telemetry and start again; also called as a
    // player leaves or the relay ends, so the last seconds before a kick are not lost.
    private void TakeCounters(Player player)
    {
        var connection = player.ReliableConnection;
        _telemetry?.Player(player.Slot).Counters(player.StarvedTicks, player.Folds, connection.ResendRequests, connection.Retransmits);
        player.StarvedTicks = 0;
        player.Folds = 0;
        player.InputsReceived = 0;
        connection.ResetStats();
    }

    private void Cleanup()
    {
        foreach (var player in _players)
        {
            if (player == null) continue;
            player.ReliableConnection.SendSignalPacket(new DisconnectPacket());
            TakeCounters(player);
        }
        foreach (var observer in _observerStream?.Live() ?? [])
            lock (observer) observer.Connection?.SendSignalPacket(new DisconnectPacket());

        _telemetry?.End(_clock.Elapsed.TotalMilliseconds);
        TelemetrySink.WakeSender();
        _tickLog?.Close();
        if (_tickLog?.Error is { } tickLogError) Logger.Warn($"Tick log {_tickLog.Path} failed: {tickLogError}");

        // Stopped before the observers' last flush (up to 2 s): a managed relay exits on it, and
        // its node allows 2 s from stop to exit (Managed.StopGraceMs).
        Stopped?.Invoke(this);
        _observerStream?.Close();
        _serverUdpClient.Close();
        _networkThread?.Join(TimeSpan.FromSeconds(1));
        Logger.Info("Server stopped");
    }

    private void ReceiveLoop(CancellationToken cancellationToken)
    {
        using var logScope = ScopeContext.PushProperty("relay", _logScope);
        while (!cancellationToken.IsCancellationRequested)
        {
            UdpReceiveResult result;
            try
            {
                result = _serverUdpClient.ReceiveAsync(cancellationToken).AsTask().GetAwaiter().GetResult();
            }
            catch (OperationCanceledException)
            {
                return;
            }
            catch (ObjectDisposedException)
            {
                return;
            }
            // A player whose game closed: Windows reports the ICMP "port unreachable" our
            // next packet to them gets as a reset on this socket. It killed this thread, and
            // the unhandled exception took the whole Blaze server down with it.
            catch (SocketException ex) when (ex.SocketErrorCode is SocketError.ConnectionReset or SocketError.ConnectionRefused)
            {
                continue;
            }

            try
            {
                var packet = PacketDecoder.Decode(result.Buffer);
                if (LagSim.Instance is { } lagSim)
                    lagSim.Pass(result.RemoteEndPoint, true, () => _incomingPacketQueue.Enqueue((result.RemoteEndPoint, packet, _clock.Elapsed.TotalMilliseconds)));
                else
                    _incomingPacketQueue.Enqueue((result.RemoteEndPoint, packet, _clock.Elapsed.TotalMilliseconds));
                if (Logger.IsTraceEnabled) Logger.Trace($"Received from: {result.RemoteEndPoint.Address} {packet}");
            }
            catch (Exception ex)
            {
                // Anyone can send the port garbage: counted (LogConnectionStats), never dumped.
                Interlocked.Increment(ref _undecodable);
                if (Logger.IsDebugEnabled)
                    Logger.Debug($"Undecodable datagram from {result.RemoteEndPoint} ({result.Buffer.Length} bytes): {ex.Message}");
            }
        }
    }

    private void ProcessIncomingPackets()
    {
        int count = _incomingPacketQueue.Count;
        var observers = _observerStream?.Live();
        for (var i = 0; i < count; i++)
        {
            try
            {
                if (!_incomingPacketQueue.TryDequeue(out var tuple))
                {
                    return;
                }

                var sender = tuple.Sender;
                var packet = tuple.Packet;
                var player = PlayerAt(sender);
                if (player is null && observers is not null && ObserverPacket(observers, sender, packet, tuple.ReceivedMs)) continue;

                if (player is not null) player.ReliableConnection.LastReceiveMs = _clock.ElapsedMilliseconds;
                if (player is null) NoteStranger(sender, packet); else _telemetry?.Player(player.Slot).Arrival(tuple.ReceivedMs);

                if (packet.Header.IsSignalPacket)
                {
                    switch (packet.Header.SignalType)
                    {
                        case SignalType.ConnectionRequest:
                        {
                            if (_standalone)
                            {
                                var connectPacket = ConnectPacket.FromHeader(packet.Header);
                                if (_players.Count(p => p is not null) >= _maxClients)
                                {
                                    break;
                                }

                                if (player is not null)
                                {
                                    player.ReliableConnection.SendSignalPacket(new ConnectionAcceptPacket(connectPacket.PlayerIdentifier));
                                    break;
                                }

                                byte slot = (byte)Array.IndexOf(_players, null);
                                CreatePlayer(connectPacket.PlayerIdentifier, sender, slot);
                            }
                            else
                            {
                                var connectPacket = ConnectPacket.FromHeader(packet.Header);

                                if (player is not null)
                                {
                                    player.ReliableConnection.SendSignalPacket(new ConnectionAcceptPacket(connectPacket.PlayerIdentifier));
                                    break;
                                }

                                if (TakeJoiningSlot(sender.Address, out var slot))
                                {
                                    CreatePlayer(connectPacket.PlayerIdentifier, sender, slot);
                                }
                                else
                                {
                                    Logger.Debug($"Player [{sender}] tried to join, but he is not in JoiningPlayers");
                                }
                            }

                            break;
                        }
                        case SignalType.Disconnect:
                        {
                            if (player != null)
                            {
                                RemovePlayer(player, "disconnected");
                                Logger.Info($"Player {player} has left the server");
                            }

                            break;
                        }
                        case SignalType.ResendRequest:
                        {
                            if (player is not null)
                            {
                                player.ReliableConnection.RetransmitFrom(ResendRequest.FromHeader(packet.Header).MissingSequenceNumber);
                            }

                            break;
                        }
                    }

                    continue;
                }

                if (!packet.Header.IsReliablePacket || player is null)
                {
                    continue;
                }

                player.ReliableConnection.AcknowledgeUpTo(packet.Header.Acknowledgment);

                long now = _clock.ElapsedMilliseconds;

                uint missingSeq = 0;
                bool kicked = false;
                for (int j = packet.SubPackets.Count - 1; j >= 0 && !kicked; j--)
                {
                    var subPacket = packet.SubPackets[j];
                    uint effectiveSeq = packet.Header.SequenceNumber - (uint)j;

                    bool isNewPacket = player.ReliableConnection.TryAcceptIncoming(effectiveSeq, out var gap);
                    missingSeq = gap;
                    if (!isNewPacket) continue;

                    if (subPacket.Sync is { } sync)
                    {
                        player.ReliableConnection.LastEcho = sync.LocalTimestamp;
                        player.ReliableConnection.LastEchoReceivedTick = now;
                        // Older bundled entries carry stale timestamps (loss delay), so only the newest gives an RTT sample.
                        if (j == 0)
                        {
                            player.ReliableConnection.OnSyncReceived(sync.ReflectedTimestamp, (long)tuple.ReceivedMs);
                            if (sync.ReflectedTimestamp != 0) _telemetry?.Player(player.Slot).Rtt((uint)tuple.ReceivedMs - sync.ReflectedTimestamp);
                        }
                    }

                    switch (subPacket)
                    {
                        case SyncSubPacket:
                            break;
                        case LobbyMessageSubPacket lobby:
                        {
                            _tickLog?.Write(new { k = "lobby", slot = player.Slot, seq = effectiveSeq, n = _lobbyMessages++, p = TickLog.Bytes(subPacket) });
                            // Its sync block is about the sender's link to us, not anyone else's.
                            lobby.Sync = null;
                            var ready = _lobbyGrouper?.Add(player.Slot, lobby, lobby.Payload.Length, now) ?? [(player.Slot, lobby)];
                            // Experiment D3: fragment order and framing. The header layout is unknown, so its first bytes.
                            if (Logger.IsDebugEnabled)
                                Logger.Debug($"LOBBYFRAG slot {player.Slot} seq {effectiveSeq} entry {j}/{packet.SubPackets.Count} " +
                                             $"len {lobby.Payload.Length} head {Convert.ToHexString(lobby.Payload, 0, Math.Min(16, lobby.Payload.Length))} " +
                                             $"{(ready.Count == 0 ? $"held ({_lobbyGrouper!.HeldCount})" : "forwarded")}");
                            ForwardLobbyFragments(ready);
                            break;
                        }
                        case ReadinessSubPacket readiness:
                        {
                            if (readiness.Ready)
                            {
                                if (!player.Ready) _telemetry?.Event("ready", player.Slot, detail: new { ms_since_join = now - player.JoinedMs });
                                _tickLog?.Write(new { k = "ready", slot = player.Slot });
                                player.Ready = true;
                                _loadDeadline.Ready(now);
                                StartIfAllReady(observers);
                            }

                            break;
                        }
                        case PlayerInputSubPacket playerInput:
                            // An input every other game would get mis-framed or oversized
                            // (MaxInputBytes), or a queue no stall explains (MaxPendingInputs):
                            // only a modified or broken client sends these, and it is kicked before
                            // the input is queued. Dropping the input or sending Empty in its place
                            // would leave its own copy applying inputs nobody else has (the consumed
                            // counts no longer match what it queued) until the sync vote dropped it;
                            // a kick is a roster change every remaining copy gets the same way.
                            // Kinds: 1..4, optionally with bit 8, a flag the game's own parser masks
                            // off (online/client/match/versus_repeat.cpp); above 15 it overflows the 4-bit nibble.
                            byte inputKind = (byte)playerInput.InputKind;
                            if (inputKind > 15 || (inputKind & ~8) is < 1 or > 4 ||
                                playerInput.Payload.Length > MaxInputBytes || player.PendingInputCount >= MaxPendingInputs)
                            {
                                Kick(player, $"bad input: kind {(byte)playerInput.InputKind}, {playerInput.Payload.Length} bytes, {player.PendingInputCount} queued");
                                kicked = true;
                                break;
                            }
                            // Test rigs: every input (Guaranteed ones end with the sender's
                            // sync-check record: tag byte, then two 32-bit values).
                            if (LagSim.Instance is not null && Logger.IsDebugEnabled)
                                Logger.Debug($"INPUTDUMP slot {player.Slot} t {_ticksRun} q {player.PendingInputCount} {playerInput.InputKind} {Convert.ToHexString(playerInput.Payload)}");
                            if (_matchStartedMs >= 0) _syncVote.Add(player.Slot, playerInput, now);
                            if (_matchStartedMs >= 0 && !_playStarted && SyncVote.HasRecord(playerInput))
                            {
                                _playStarted = true;
                                Logger.Info($"Play started ({now - _matchStartedMs} ms after the games loaded)");
                                PlayStarted?.Invoke();
                                _telemetry?.Event("start", reason: "play", detail: new { ms_since_loaded = now - _matchStartedMs });
                                _tickLog?.Write(new { k = "play" });
                            }
                            player.EnqueueInput(playerInput);
                            // Against this tick's deadline (it moves on after the tick): negative = arrived before it.
                            _telemetry?.Player(player.Slot).Input(tuple.ReceivedMs - _nextTickDeadlineMs, player.PendingInputCount);
                            break;
                    }
                }
                if (kicked) continue;

                if (missingSeq > 0)
                {
                    player.ReliableConnection.RequestResend(missingSeq);
                }

                if (now - player.ReliableConnection.LastSyncSentMs > SyncIntervalMs)
                {
                    player.ReliableConnection.BuildAndSendSyncPing();
                }
            }
            catch (Exception ex)
            {
                Logger.Warn("Error while processing packet");
                Logger.Warn(ex);
            }
        }
    }

    private void ForwardLobbyFragments(List<(byte Sender, LobbyMessageSubPacket Fragment)> fragments)
    {
        foreach (var (from, fragment) in fragments)
            foreach (var peer in _players)
                if (peer is not null && peer.Slot != from) peer.ReliableConnection.Send([fragment]);
        if (_observerStream is null) return;
        // C3b: once the match's rounds began, lobby messages ride the observers' stream in tick
        // order (and behind the delay); a mid-match joiner would get them before its setup ends.
        if (_observerStream.Ticking)
        {
            foreach (var (from, fragment) in fragments)
                foreach (var message in _lobbyAssembler.Add(from, fragment.Payload))
                    _observerStream.Lobby((uint)_ticksRun, from, message);
            return;
        }
        // Before the match: the observers' writer threads send these over their games'
        // connections; this thread only appends them.
        foreach (var (_, fragment) in fragments) _observerStream.PreMatchLobby(fragment);
    }

    private void BroadcastRosterUpdate()
    {
        _roster.UpdateRoster(_players);
        _tickLog?.Write(new { k = "roster", v = _roster.Version, mask = _roster.Mask });
        foreach (var player in _players)
        {
            if (player is null) continue;
            player.ReliableConnection.Send([new RosterUpdateSubPacket(_roster)]);
        }
        foreach (var observer in _observerStream?.Live() ?? [])
            lock (observer) observer.Connection?.Send([new RosterUpdateSubPacket(_roster)]);
    }

    private void KeepaliveConnections()
    {
        var now = _clock.ElapsedMilliseconds;
        foreach (var player in _players)
        {
            if (player is null) continue;

            player.ReliableConnection.RetransmitOverdue();

            if (now - player.ReliableConnection.LastAnySendMs > KeepaliveMs)
            {
                player.ReliableConnection.BuildAndSendSyncPing();
            }

            long silence = now - player.ReliableConnection.LastReceiveMs;

            long stallKickMs = _matchStartedMs < 0 ? StallKickLoadingMs : StallKickMs;
            if (silence >= stallKickMs)
            {
                _telemetry?.Event("kick", player.Slot, $"stalled (silent {silence} ms)");
                RemovePlayer(player, "stalled");
                Logger.Info($"Player {player} stalled. Kicking from server.");
            }
        }
    }

    private void CreatePlayer(uint playerIdentifier, IPEndPoint ipEndPoint, byte slot)
    {
        Logger.Info($"{playerIdentifier},  {ipEndPoint}, {slot}");
        var newPlayer = new Player(playerIdentifier, ipEndPoint, _serverUdpClient, _clock)
            { Slot = slot, JoinedMs = _clock.ElapsedMilliseconds, CatchUpCredit = _catchUpBurstRounds };
        // Its connection request counts as heard from: one that never sends again is stall-kicked.
        newPlayer.ReliableConnection.LastReceiveMs = _clock.ElapsedMilliseconds;
        // One joining a match in progress: its own start is now.
        if (_matchStartedMs >= 0) newPlayer.MatchStartSequence = newPlayer.ReliableConnection.NextOutgoingSequence;
        _players[slot] = newPlayer;
        // V2: players behind one address (housemates, or one game seen on two ports).
        int sharedAddress = _players.Count(p => p is not null && p != newPlayer && p.IpEndpoint.Address.Equals(ipEndPoint.Address));
        _telemetry?.Event("join", slot, detail: new { shared_address = sharedAddress });
        _tickLog?.Write(new { k = "join", slot, shared_address = sharedAddress });

        newPlayer.ReliableConnection.SendSignalPacket(new ConnectionAcceptPacket(playerIdentifier));
        BroadcastRosterUpdate();
        Logger.Info($"Player {newPlayer} joined the server");
    }

    private void RemovePlayer(Player player, string? why = null)
    {
        TakeCounters(player);
        _telemetry?.Left(player.Slot, _clock.Elapsed.TotalMilliseconds, why);
        _tickLog?.Write(new { k = "leave", slot = player.Slot, why });
        byte index = (byte)Array.IndexOf(_players, player);
        _syncVote.Forget(player.Slot);
        _players[Array.IndexOf(_players, player)] = null;
        // A head-to-head (Versus) match that lost a player is over: the game crashes when the
        // roster leaves it alone in a match (live on the rig: the remaining player's game died
        // 2 s after the other dropped). It gets no more ticks; the Blaze server ends the game
        // for it (ServerGame.RemoveParticipant) as when a peer host leaves, and the forfeit
        // decides the result.
        if (_maxClients == 2 && _matchStartedMs >= 0 && !_headToHeadOver)
        {
            _headToHeadOver = true;
            Logger.Info($"Player {player} left the head-to-head match: it is over");
        }
        if (!_headToHeadOver) BroadcastRosterUpdate();
        if (!_players.Any(p => p is not null))
        {
            Stop();
        }

        if (!_standalone)
        {
            PlayerLeavingAction?.Invoke(index);
        }
    }

    // V2: a packet from an endpoint not in the game whose address a player plays from. Traffic
    // (not a connection request) from it is most likely that player's NAT moving them to a new
    // port: the relay knows players by address and port, so their packets now go unanswered.
    // Logged once per endpoint, for the first 64.
    private void NoteStranger(IPEndPoint sender, Packet packet)
    {
        if (_strangers.Count >= 64 || !_strangers.Add(sender)) return;
        var same = _players.Where(p => p is not null && p.IpEndpoint.Address.Equals(sender.Address)).Cast<Player>().ToList();
        if (same.Count == 0) return;
        bool connecting = packet.Header.IsSignalPacket && packet.Header.SignalType == SignalType.ConnectionRequest;
        Logger.Info($"ENDPOINT {sender} ({(connecting ? "connection request" : "traffic")}) shares an address with {string.Join(", ", same)}");
        if (!connecting && same.Count == 1) _telemetry?.Player(same[0].Slot).EndpointChange();
    }

    // A packet from an observer's game (its DirtySDK connection), or a connection request from an
    // observer's address: false when it is neither. Its game hears the lobby and the players'
    // roster and readiness; what it sends is acknowledged and otherwise dropped.
    private bool ObserverPacket(Observer[] observers, IPEndPoint sender, Packet packet, double receivedMs)
    {
        long now = _clock.ElapsedMilliseconds;
        Observer? observer = null;
        foreach (var o in observers)
            if (sender.Equals(o.Endpoint)) { observer = o; break; }
        if (observer is null)
        {
            var address = sender.Address.IsIPv4MappedToIPv6 ? sender.Address.MapToIPv4() : sender.Address;
            // Checked before the players' reservations, which all loopback addresses share
            // (JoinKey), so on loopback the exact address decides and an address that carried an
            // observer never becomes a player. Elsewhere an observer and a player may share an
            // address (one NAT): a player Blaze reserved there takes the next new endpoint, since
            // a player's game connects within seconds of its reservation while an observer's
            // walks its menus first (HYPOTHESIS: no identifier in the request tells them apart).
            bool playerFirst = !IPAddress.IsLoopback(address) && HasJoiningSlot(address);
            bool observerAddress = false;
            foreach (var o in observers)
            {
                if (!o.Address.Equals(address)) continue;
                observerAddress = true;
                if (o.Connection is null) { observer = o; break; }
            }
            if (observer is null || playerFirst)
                return !playerFirst && (observerAddress || _observerAddresses.Contains(address));
            if (!packet.Header.IsSignalPacket || packet.Header.SignalType != SignalType.ConnectionRequest) return true;
            observer.Endpoint = sender;
            _observerAddresses.Add(address);
            // Accept and the roster first; the fan-out replays the lobby once its game is ready for it.
            lock (observer)
            {
                var accepted = new ReliableConnection(_serverUdpClient, sender, _clock) { LastReceiveMs = now };
                accepted.SendSignalPacket(new ConnectionAcceptPacket(ConnectPacket.FromHeader(packet.Header).PlayerIdentifier));
                accepted.Send([new RosterUpdateSubPacket(_roster)]);
                observer.Connection = accepted;
            }
            Logger.Info($"Observer {observer} connected (roster v{_roster.Version})");
            _tickLog?.Write(new { k = "observer", ev = "connect", name = observer.Name });
            return true;
        }

        lock (observer) return ObserverReceive(observer, packet, receivedMs, now);
    }

    // What an admitted observer's game sent (lock (observer) held).
    private bool ObserverReceive(Observer observer, Packet packet, double receivedMs, long now)
    {
        var connection = observer.Connection!;
        connection.LastReceiveMs = now;
        // Security fix 11 (rate-limited): its acks and syncs run well under this; a flood ends it.
        if (now / 1000 != observer.PacketSecond) (observer.PacketSecond, observer.PacketsThisSecond) = (now / 1000, 0);
        if (++observer.PacketsThisSecond > ObserverPacketsPerSecond)
        {
            _observerStream!.Drop(observer, $"its game sent over {ObserverPacketsPerSecond} packets in a second");
            return true;
        }
        if (packet.Header.IsSignalPacket)
        {
            switch (packet.Header.SignalType)
            {
                case SignalType.ConnectionRequest:
                    connection.SendSignalPacket(new ConnectionAcceptPacket(ConnectPacket.FromHeader(packet.Header).PlayerIdentifier));
                    break;
                case SignalType.Disconnect:
                    _observerStream!.Drop(observer, "its game disconnected");
                    break;
                case SignalType.ResendRequest:
                    connection.RetransmitFrom(ResendRequest.FromHeader(packet.Header).MissingSequenceNumber);
                    break;
            }
            return true;
        }
        if (!packet.Header.IsReliablePacket) return true;

        connection.AcknowledgeUpTo(packet.Header.Acknowledgment);
        uint missingSeq = 0;
        for (int j = packet.SubPackets.Count - 1; j >= 0; j--)
        {
            var subPacket = packet.SubPackets[j];
            if (!connection.TryAcceptIncoming(packet.Header.SequenceNumber - (uint)j, out missingSeq)) continue;
            if (subPacket.Sync is { } sync)
            {
                connection.LastEcho = sync.LocalTimestamp;
                connection.LastEchoReceivedTick = now;
                if (j == 0) connection.OnSyncReceived(sync.ReflectedTimestamp, (long)receivedMs);
            }
            switch (subPacket)
            {
                case ReadinessSubPacket { Ready: true }:
                    observer.Ready = true;
                    SendObserverReady(observer);
                    break;
                case LobbyMessageSubPacket or PlayerInputSubPacket:
                    observer.Ignored++;
                    // Its game's first lobby message (its first ParallelSync post) says its lobby
                    // streams are up: the pre-match lobby can go now; sent earlier, it was lost.
                    if (subPacket is LobbyMessageSubPacket && !observer.LobbyReady)
                    {
                        observer.LobbyReady = true;
                        Logger.Info($"Observer {observer}'s game is ready for the lobby");
                        _observerStream!.Wake();
                    }
                    break;
            }
        }
        if (missingSeq > 0) connection.RequestResend(missingSeq);
        if (now - connection.LastSyncSentMs > SyncIntervalMs) connection.BuildAndSendSyncPing();
        return true;
    }

    // An observer's game starts its match once the players' has started and it is ready itself.
    private void SendObserverReady(Observer observer)
    {
        lock (observer)
        {
            if (_matchStartedMs < 0 || !observer.Ready || observer.ReadySent || observer.Connection is null) return;
            observer.ReadySent = true;
            observer.Connection.Send([new ReadinessSubPacket(true)]);
        }
        Logger.Info($"Observer {observer} starts the match");
    }

    // Every tick: keepalives and resends for observers' games, a quiet drop for one silent for
    // ObserverSilenceMs, and the observers whose streams ended are forgotten.
    private void KeepObservers()
    {
        if (_observerStream is null) return;
        long now = _clock.ElapsedMilliseconds;
        foreach (var observer in _observerStream.Live())
            lock (observer)
            {
                var connection = observer.Connection;
                if (connection is null) continue;
                connection.RetransmitOverdue();
                if (now - connection.LastAnySendMs > KeepaliveMs) connection.BuildAndSendSyncPing();
                if (now - connection.LastReceiveMs >= ObserverSilenceMs)
                    _observerStream.Drop(observer, $"its game was silent for {now - connection.LastReceiveMs} ms");
            }
        while (_observerStream.TryTakeGone(out var gone))
            lock (gone) gone.Connection?.SendSignalPacket(new DisconnectPacket());
    }

    private void StartIfAllReady(Observer[]? observers)
    {
        if (_matchStartedMs >= 0 || !AllPlayersReady()) return;
        // A head-to-head game left alone in a match crashes (RemovePlayer); Blaze ends that game.
        if (_maxClients == 2 && _players.Count(p => p is not null) < 2) return;
        Logger.Info("All players are done loading, the game will start now");
        _matchStartedMs = _clock.ElapsedMilliseconds;
        _telemetry?.Event("start", reason: "loaded");
        _tickLog?.Write(new { k = "start" });
        foreach (var peer in _players)
            if (peer is not null) peer.MatchStartSequence = peer.ReliableConnection.NextOutgoingSequence;
        foreach (var peer in _players)
        {
            if (peer is null) continue;
            peer.ReliableConnection.Send([new ReadinessSubPacket(true)]);
        }
        foreach (var observer in observers ?? []) SendObserverReady(observer);
    }

    // Before the match: drop the games still loading past the deadline, and start once the games
    // left have all loaded. The start was only checked when a ready arrived, so a player who left
    // (or was kicked as silent) while loading left the others waiting even when all of them were ready.
    private void CheckLoading()
    {
        if (LagKickEnabled && _loadDeadline.Expired(_clock.ElapsedMilliseconds))
            foreach (var player in _players)
                if (player is not null && !player.Ready)
                    Kick(player, $"still loading {LoadDeadline.LimitMs} ms after the first game loaded");
        StartIfAllReady(_observerStream?.Live());
    }

    private bool AllPlayersReady()
    {
        var allReady = false;
        foreach (var player in _players)
        {
            if (player is null) continue;
            if (!player.Ready)
            {
                allReady = false;
                break;
            }

            allReady = true;
        }

        return allReady;
    }

    public bool AddJoiningPlayer(byte slot, string ipAddress)
    {
        if (_players.Count(p => p is not null) >= _maxClients)
        {
            return false;
        }
        var key = JoinKey(ipAddress);
        lock (_joiningPlayers)
        {
            if (!_joiningPlayers.TryGetValue(key, out var slots)) _joiningPlayers[key] = slots = new Queue<byte>();
            if (!slots.Contains(slot)) slots.Enqueue(slot);
        }
        return true;
    }

    // Every loopback address is this machine (a same-PC test registers 127.0.0.1
    // from the Blaze connection while the game sends from 127.0.0.2).
    private static string JoinKey(string ipAddress) =>
        IPAddress.TryParse(ipAddress, out var ip) ? JoinKey(ip) : ipAddress;

    private static string JoinKey(IPAddress ip)
    {
        if (ip.IsIPv4MappedToIPv6) ip = ip.MapToIPv4();
        return IPAddress.IsLoopback(ip) ? "loopback" : ip.ToString();
    }

    // C11: the node's revoke command (managed relays).
    public void RevokeObserver(string name) => _observerStream?.Revoke(name);

    private bool HasJoiningSlot(IPAddress sender)
    {
        lock (_joiningPlayers) return _joiningPlayers.TryGetValue(JoinKey(sender), out var slots) && slots.Count > 0;
    }

    private bool TakeJoiningSlot(IPAddress sender, out byte slot)
    {
        slot = 0;
        var key = JoinKey(sender);
        lock (_joiningPlayers)
        {
            if (!_joiningPlayers.TryGetValue(key, out var slots) || slots.Count == 0) return false;
            slot = slots.Dequeue();
            if (slots.Count == 0) _joiningPlayers.Remove(key);
        }
        return true;
    }
    
    // The player whose endpoint this is, the first in slot order as before (per packet: no
    // closure, no allocation).
    private Player? PlayerAt(IPEndPoint sender)
    {
        foreach (var p in _players)
            if (p != null && p.IpEndpoint.Equals(sender)) return p;
        return null;
    }

    // Per tick, reused (cleared and refilled): the connected players in slot order and their
    // inputs this round. Never kept past the round: what is sent gets its own lists, which a
    // retransmit re-encodes (ReliableConnection keeps the packet).
    private readonly List<Player> _connected = new();
    private readonly Dictionary<Player, PlayerInputSubPacket> _inputs = new();

    private List<Player> Connected()
    {
        _connected.Clear();
        foreach (var p in _players)
            if (p is not null) _connected.Add(p);
        return _connected;
    }

    // The round as the tick log keeps it (only when the log is on: a pooled line).
    private void LogRound(bool catchUp, List<Player> connected)
    {
        if (_tickLog is not { } log) return;
        var line = log.Rent(_ticksRun, catchUp, _roster.Version);
        foreach (var p in connected)
        {
            var input = _inputs[p];
            line.Add(new TickLog.Entry(p.Slot, (byte)input.InputKind, p.InputsConsumedSinceLastTick, input.Payload));
        }
        log.Tick(line);
    }

    // The inputs of every other connected player, in slot order: a new list per packet.
    private List<PlayerInputSubPacket> Others(List<Player> connected, Player recipient)
    {
        var others = new List<PlayerInputSubPacket>(connected.Count);
        foreach (var p in connected)
            if (p != recipient) others.Add(_inputs[p]);
        return others;
    }

    private void BuildAndSendCombinedInputs()
    {
        if (_headToHeadOver) return;
        var connected = Connected();
        if (connected.Count == 0) return;
        bool everSent = false, anyInputThisTick = false;
        foreach (var p in connected)
        {
            everSent |= p.HasEverSentInput;
            anyInputThisTick |= p.HasPendingInput;
        }
        if (!everSent) return;

        _consecutiveEmptyTicks = anyInputThisTick ? 0 : _consecutiveEmptyTicks + 1;
        if (_consecutiveEmptyTicks >= SendConsecutiveEmptyTicksAmount)
        {
            if (_consecutiveEmptyTicks >= ServerShutdownAfterNConsecutiveEmptyTicks)
            {
                Stop();
            }

            return;
        }

        _inputs.Clear();
        foreach (var p in connected) _inputs[p] = p.TakeInputForTick();
        LogRound(false, connected);
        _observerStream?.Tick((uint)_ticksRun, false, _roster.Version, connected, _inputs);

        foreach (var recipient in connected)
        {
            // One input per other player in the roster, in slot order. Alone (the other player
            // left a Versus game), none: the game reads as many entries as its roster names
            // other players, and the made-up Disconnected entry it was sent instead crashed the
            // remaining player's game (a copy of garbage lengths) seconds after the other left.
            var others = Others(connected, recipient);

            var combined = new CombinedInputSubPacket
            {
                RecipientInputsConsumedSinceLastTick = recipient.InputsConsumedSinceLastTick,
                RosterVersion = _roster.Version,
                PlayerCount = Math.Max(2, connected.Count),
                OtherPlayers = others,
            };
            recipient.ReliableConnection.Send([combined]);
            recipient.ResetConsumedCount();
        }
    }

    // One extra tick for the players with a backlog: each gets its next input in, every other
    // player an Empty entry (as when an input is late) and nothing of theirs is used. No input is
    // skipped, so every copy - the backlogged player's own, which applies its inputs from the
    // consumed count - simulates the same inputs.
    private void BuildAndSendCatchUpTick()
    {
        if (_headToHeadOver) return;
        var connected = Connected();
        foreach (var p in connected) p.CatchUpCredit = Math.Min(_catchUpBurstRounds, p.CatchUpCredit + 1.0 / CatchUpRefillTicks);
        if (connected.Count < 2) return;
        bool backlog = false;
        foreach (var p in connected) backlog |= CatchingUp(p);
        if (!backlog) return;

        foreach (var p in connected) if (CatchingUp(p)) _telemetry?.Player(p.Slot).CatchUp();
        _inputs.Clear();
        foreach (var p in connected)
        {
            if (CatchingUp(p))
            {
                p.CatchUpCredit--;
                _inputs[p] = p.TakeInputForTick();
            }
            else _inputs[p] = new PlayerInputSubPacket(InputPayloadKind.Empty, Array.Empty<byte>());
        }
        LogRound(true, connected);
        _observerStream?.Tick((uint)_ticksRun, true, _roster.Version, connected, _inputs);
        _catchUpTicks++;
        foreach (var recipient in connected)
        {
            var combined = new CombinedInputSubPacket
            {
                RecipientInputsConsumedSinceLastTick = recipient.InputsConsumedSinceLastTick,
                RosterVersion = _roster.Version,
                PlayerCount = Math.Max(2, connected.Count),
                OtherPlayers = Others(connected, recipient),
            };
            recipient.ReliableConnection.Send([combined]);
            recipient.ResetConsumedCount();
        }
    }

    private static bool CatchingUp(Player p) => p.PendingInputCount > CatchUpBacklog && p.CatchUpCredit >= 1;
}
