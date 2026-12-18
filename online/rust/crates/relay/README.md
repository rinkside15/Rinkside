# rinkside-relay

A drop-in replacement for `online/zamboni/ZamboniDedicated` (the C# Zamboni game relay): the same
command lines (`--managed ...` for rinkside-node, the positional standalone CLI), the same UDP wire
format, the same managed stdin/stdout JSON lines and exit codes, the same observer TCP stream, the
same telemetry lines and tick-log files. Its behaviour is pinned by the black-box harness in
`../relay-harness` (`rinkside-relay-harness conformance --exe <this binary>`), which passes against
the C# relay first. Reference for the behaviour: `documentation/servers/zamboni.md`.

## Module layout

One module per C# file or concern, ported bottom-up:

| Module | C# source | What |
|---|---|---|
| `main.rs` | `Program.cs` | CLI dispatch: `--managed` or the positional standalone CLI |
| `managed.rs` | `Managed.cs`, `ManagedCommand.cs` | managed mode: flags, stdin commands, stdout events, exit codes |
| `log.rs` | NLog setup | levels 0-6, the NLog line layout, console / stderr / `logs/server-<date>.log` |
| `json.rs` | System.Text.Json | string escaping identical to its default encoder, so lines match byte for byte |
| `protocol/packet.rs` | `Protocol/Packets/**`, `PacketDecoder.cs`, `PacketEncoder.cs` | header, sub-packets, sync block, decode (same rejections), encode |
| `protocol/reliable.rs` | `ReliableConnection.cs`, `RttEstimator.cs` | sequences, acks, resend requests, go-back-N bursts, redundancy, sync pings |
| `protocol/lobby_group.rs` | `LobbyFragmentGrouper.cs` | holding other senders' lobby fragments while one message is open |
| `lagsim.rs` | `LagSim.cs`, `LagProfile.cs` | `NHL_DEDICATED_LAG`: per-player delay, jitter, loss, bursts, hitches (same seeded RNG as .NET) |
| `ctrlc.rs` | `Program.cs` | standalone Ctrl+C (CancelKeyPress): swallow it and stop the relay cleanly |
| `tick_clock.rs` | `TickClock.cs`, `Dedicated.MainLoop` | the default sleep loop and the precise clock (`NHL_DEDICATED_TICKCLOCK=1`) |
| `player.rs` | `Player.cs`, `Roster.cs` | a player's input queue (folds, weights), lag bookkeeping; the roster mask |
| `sync_vote.rs` | `SyncVote.cs` | who is out of step |
| `dedicated/mod.rs` | `Dedicated.cs` | the relay: construction, threads, tick order, players, join slots, cleanup |
| `dedicated/incoming.rs` | `Dedicated.ProcessIncomingPackets` | signals, acks, sub-packets, the bad-input kick |
| `dedicated/rounds.rs` | `BuildAndSendCombinedInputs`, `BuildAndSendCatchUpTick` | input rounds and catch-up rounds |
| `dedicated/kicks.rs` | `CheckLaggingPlayers`, `KeepaliveConnections`, `CheckLoading`, `CheckSyncVote` | lag, stall, load and vote kicks |
| `dedicated/observers.rs` | `ObserverPacket`, `ObserverReceive`, `KeepObservers` | an observer's game as a hidden DirtySDK peer |
| `observer/stream.rs` | `ObserverStream.cs` | TCP listener, hellos, the frame log (memory then spill file), fan-out, checkpoint votes |
| `observer/token.rs` | `ObserverToken.cs` | HMAC tokens |
| `observer/checkpoint.rs` | `CheckpointCompare.cs` | per-faceoff checkpoint comparison lines |
| `observer/lobby_assembler.rs` | `LobbyAssembler` | whole lobby messages for LOBBY frames |
| `telemetry/sink.rs` | `TelemetrySink.cs`, `TelemetryUploader.cs` | the line queue and its uploader |
| `telemetry/stats.rs` | `RelayTelemetry.cs`, `PlayerStats.cs` | per-interval tick and player lines, events |
| `ticklog.rs` | `TickLog.cs` | the tick log writer thread and its line formats |

## Threads, not tokio

The relay is a fixed-rate loop: every 33.3 ms one tick drains what arrived, builds and sends the
round, then runs the checks, all in a fixed order that the games' lockstep depends on. That is one
thread that owns all match state with no locks, which is what the C# relay does too. Around it:
one blocking UDP receive thread (decodes and queues), the tick-log writer, the observer listener,
one short-lived thread per TCP hello, and the observer fan-out thread. None of them waits on many
sockets at once, so an async runtime would add a dependency and a scheduler between the tick and
the clock without removing a single thread that matters. Plain `std::thread` keeps the tick's
timing in our hands (high-resolution sleeps, an above-normal priority for the precise clock).

## Port status and differences

See the "Rust port" section of `documentation/servers/zamboni.md`.
