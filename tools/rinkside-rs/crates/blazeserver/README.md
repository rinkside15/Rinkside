# rinkside-blaze

The Rust port of RinkSide's Blaze server (`tools/blazeserver`, C#). The plan, the inventory and what
the port must not carry over: [documentation/servers/blaze-rust-port.md](../../../../documentation/servers/blaze-rust-port.md).

Status: phase 4.2. Sign-in works end to end (redirector, Util, Authentication, UserSessions,
presence, `GET /status`); games, rooms, clubs, stats, the database and Ultimate Team do not exist yet.
Run it in place of `blazeserver.exe`, in the folder with the slot's `zamboni-config.yml`.

```
cargo build --release -p rinkside-blaze -p rinkside-blaze-proto -p rinkside-blaze-harness   # from tools/rinkside-rs
target/release/rinkside-blaze-harness conformance --blaze target/release/rinkside-blaze.exe
target/release/rinkside-blaze-harness bench --blaze target/release/rinkside-blaze.exe --impl rust
```

## Layout

One binary, with the modules the plan gave as crates (they become crates when they grow):

| Module | Plan crate | What |
|---|---|---|
| `main.rs` | blazeserver | start-up: config, log, listeners, presence |
| `config.rs` | blazeserver | `zamboni-config.yml`: every `ZamboniConfig.cs` key and default, a small YAML parser |
| `log.rs` | blazeserver | NLog's layout, stdout plus `logs/server-[slot-]<date>.log` beside the binary |
| `api.rs` | blazeserver | HTTP `GET /<ApiServerIdentifier>/status` |
| `net/conn.rs` | blaze-net | per-connection reader and bounded writer, frame limit, idle timeout, replies before waiting notifications |
| `net/dispatch.rs` | blaze-net | (component, command) -> handler, routing errors, the sign-in gate, not-ported commands |
| `state/mod.rs` | blaze-core | signed-in players, known users, the outdated list |
| `state/presence.rs` | blaze-core | presence to the match server, signing out outdated players |
| `links/matchserver.rs` | blaze-links | verify, account name, presence (ureq on the blocking pool) |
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

## Differences from C#

See the port document, "Phase 4.2: deviations".
