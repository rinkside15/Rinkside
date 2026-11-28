# rinkside-blaze

The Rust port of RinkSide's Blaze server (`tools/blazeserver`, C#). The plan, the inventory and what
the port must not carry over: [documentation/servers/blaze-rust-port.md](../../../../documentation/servers/blaze-rust-port.md).

Status: phase 4.3 (games). Sign-in, GameManager (create, join, state, settings, sessions, mesh
reports, leaving, matchmaking, game lists), in-game chat, presence with statuses and games, telemetry
events, Versus forfeits, draining, `GET /status` and the observer routes. Not yet: rooms, playgroups,
vote kick, the game server link (ZProtocol, node link: every game is peer hosted, so no game takes
observers), clubs, stats, the database and Ultimate Team.
Run it in place of `blazeserver.exe`, in the folder with the slot's `zamboni-config.yml`.

```
cargo build --release -p rinkside-blaze -p rinkside-blaze-proto -p rinkside-blaze-harness   # from tools/rinkside-rs
target/release/rinkside-blaze-harness conformance --blaze target/release/rinkside-blaze.exe
target/release/rinkside-blaze-harness bench --blaze target/release/rinkside-blaze.exe --impl rust [--games]
```

## Layout

One binary, with the modules the plan gave as crates (they become crates when they grow):

| Module | Plan crate | What |
|---|---|---|
| `main.rs` | blazeserver | start-up: config, log, listeners, background tasks |
| `config.rs` | blazeserver | `zamboni-config.yml`: every `ZamboniConfig.cs` key and default, a small YAML parser |
| `log.rs` | blazeserver | NLog's layout, stdout plus `logs/server-[slot-]<date>.log` beside the binary |
| `api.rs` | blazeserver | HTTP `GET /<ApiServerIdentifier>/status`, the observer routes with `ObserverKey` |
| `net/mod.rs` | blaze-net | listeners (accept backlog 4096 through SOMAXCONN_HINT on Windows) |
| `net/conn.rs` | blaze-net | per-connection reader and bounded writer, frame limit, idle timeout, replies before waiting notifications |
| `net/dispatch.rs` | blaze-net | (component, command) -> handler, routing errors, the sign-in gate, not-ported commands |
| `state/mod.rs` | blaze-core | signed-in players, known users, the outdated list, the shared state |
| `state/games.rs` | blaze-core | games, rosters, the search queue and game lists under one lock; join, leave, end, with their notifications |
| `state/presence.rs` | blaze-core | presence to the match server (statuses, games), signing out outdated players |
| `state/telemetry.rs` | blaze-core | game events as NDJSON to `/api/server/telemetry` every 10 s |
| `state/forfeit.rs` | blaze-core | a Versus player leaving in play: decided after 30 s, posted with retries |
| `state/ranked.rs` | blaze-core | ranked games' name labels from `/api/players/<name>` |
| `state/drain.rs` | blaze-core | the drain file: no new games, searches ended, exit 0 when nothing is left |
| `links/matchserver.rs` | blaze-links | verify, account name, presence, posts (ureq on the blocking pool) |
| `components/game_manager.rs` | blaze-core | GameManager's game commands and the roles they need |
| `components/matchmaking.rs` | blaze-core | searches, the 5 s matchmaking tick, open lobbies, matchmade games |
| `components/game_lists.rs` | blaze-core | game browser lists and the lobby pass |
| `components/messaging.rs` | blaze-core | chat to a game's players or to users |
| `components/*.rs` | blaze-core | redirector, util, authentication, user_sessions |

Messages are the typed structs `rinkside-blaze-proto` generates at build time from
`fixtures/schema.json` (`blaze_proto::types`, see that crate's `build.rs`); nothing generated is
committed.

## Rules it keeps (and C# does not)

- A frame header claiming more than 1 MiB closes the connection before anything is allocated.
- Every request body is decoded with blaze-proto's limits (depth 32, 200,000 values); a body it
  refuses, or a member of the wrong wire type, closes the connection.
- No send lock shared between connections: each has a writer task with a queue of 1024 frames; a
  client that lets it fill is dropped.
- A connection silent for 120 s (preAuth's `connIdleTimeout`) is closed.
- Before sign-in only Redirector, Util, Authentication and UserSessions answer; every other component
  answers ERR_AUTHENTICATION_REQUIRED.
- A player is in one game at a time; a disconnect takes them out of it, their search and their lists.
- A mesh report or removePlayer removes only a member of that game; another member's session data
  carries no address.

## Differences from C#

See the port document, "Phase 4.2: deviations" and "Phase 4.3: deviations".
