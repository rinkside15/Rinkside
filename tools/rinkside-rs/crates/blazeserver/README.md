# rinkside-blaze

The Rust port of RinkSide's Blaze server (`tools/blazeserver`, C#). The plan, the inventory and what
the port must not carry over: [documentation/servers/blaze-rust-port.md](../../../../documentation/servers/blaze-rust-port.md).

Status: phase 4.4 (database). Sign-in works end to end (redirector, Util, Authentication, UserSessions,
presence, `GET /status`); with `DatabaseConnectionString` reachable: user settings, known users,
every Clubs command, and game reports to the reports tables. Games (4.3, in parallel), stats and
Ultimate Team (4.5) do not exist yet. Run it in place of `blazeserver.exe`, in the folder with the
slot's `zamboni-config.yml`.

```
cargo build --release -p rinkside-blaze -p rinkside-blaze-harness   # from tools/rinkside-rs
target/release/rinkside-blaze-harness conformance --blaze target/release/rinkside-blaze.exe [--db]
target/release/rinkside-blaze-harness dbcompat --blaze <blazeserver.exe> --blaze2 target/release/rinkside-blaze.exe
target/release/rinkside-blaze-harness bench --blaze target/release/rinkside-blaze.exe --impl rust [--db]
```

`--db` runs a throwaway `postgres:16-alpine` container (Docker, local image only).

## Layout

One binary, with the modules the plan gave as crates (they become crates when they grow):

| Module | Plan crate | What |
|---|---|---|
| `main.rs` | blazeserver | start-up: config, log, database, listeners, presence |
| `config.rs` | blazeserver | `zamboni-config.yml`: every `ZamboniConfig.cs` key and default, a small YAML parser |
| `log.rs` | blazeserver | NLog's layout, stdout plus `logs/server-[slot-]<date>.log` beside the binary |
| `api.rs` | blazeserver | HTTP `GET /<ApiServerIdentifier>/status` |
| `net/conn.rs` | blaze-net | per-connection reader and bounded writer, frame limit, idle timeout, replies before waiting notifications |
| `net/dispatch.rs` | blaze-net | (component, command) -> handler, routing errors, the sign-in gate, not-ported commands |
| `state/mod.rs` | blaze-core | signed-in players, known users, the outdated list, the database handle |
| `state/presence.rs` | blaze-core | presence to the match server, signing out outdated players |
| `links/matchserver.rs` | blaze-links | verify, account name, presence (ureq on the blocking pool) |
| `db/mod.rs` | blaze-db | the connection (Npgsql connection string), the C# tables' DDL, text-parameter queries, the game id sequence |
| `db/settings.rs`, `known_users.rs`, `clubs.rs` | blaze-db | user_settings, known_users, clubs / club_members / club_messages |
| `db/reports.rs` | blaze-db | games, reports_*, legacy *_l tables; the column allow-list |
| `db/fields.rs` | blaze-db | C# field names and integer widths from `schema.json`: report columns, club settings JSON |
| `components/*.rs` | blaze-core | redirector, util, authentication, user_sessions, clubs, reporting |

Messages are the typed structs `rinkside-blaze-proto` generates at build time from
`fixtures/schema.json` (`blaze_proto::types`, see that crate's `build.rs`); nothing generated is
committed.

## The database

`tokio-postgres` 0.7 (no TLS, as C#'s Npgsql string has none), not the sync `postgres` crate: the
server is tokio already, and the sync crate runs its own runtime per client and would block a
worker thread for every query. One connection, reopened when it drops: tokio-postgres pipelines
concurrent queries on it, so there is no pool to size (a pool is the upgrade if the queue on the
one connection shows in latency, likely with HUT in phase 4.5). Every query goes through
`Db::rows`: `query_typed` with every argument a TEXT parameter cast in the SQL (`$1::bigint`),
which is one round trip (no prepare) and keeps NUMERIC(20,0) ids exact without a decimal crate.

The tables are made with the C# statements, word for word, in the C# order, all `IF NOT EXISTS`:
a database made by C# opens unchanged, and C# opens one made here (`rinkside-blaze-harness
dbcompat` checks both ways). Club settings are stored as C#'s System.Text.Json of `ClubSettings`
(field names, enums as numbers), so either server reads the other's clubs.

No SQL text comes from a client. Report member tags and attribute names become columns as in C#,
only through the fix pass's allow-list (`[a-z0-9_]{1,63}` after lower-casing, `ctid` as `ct_id`,
quoted, at most 1000 columns a table); the table names are fixed.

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

See the port document, "Phase 4.2: deviations" and "Phase 4.4: deviations".
