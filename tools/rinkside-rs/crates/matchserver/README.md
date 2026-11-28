# rinkside-match

A drop-in Rust port of the match server, `tools/matchserver/matchserver.py`. It takes the same flags,
answers the same routes with the same JSON, and uses the same SQLite file. The Python source is the spec;
`documentation/servers/matchserver.md` describes it.

Build and run (from `tools/rinkside-rs`; don't build the whole workspace, it has Tauri apps):

    cargo build --release -p rinkside-match
    target/release/rinkside-match --db matchserver.db --http-port 8470

The website files are read from `RINKSIDE_WEB_ROOT`, else `web/` beside the executable, else
`../../../matchserver/web` from the executable (the repo layout of a `target/release` build).

## Module layout

There is one module per Python class or file. A **seam** is a module whose struct the router already
calls. Until it is ported, it behaves as Python does with that feature off or not configured.

| Module | Python | State |
|---|---|---|
| `main.rs` | `main()`, `MatchServer` | ported: one-shot commands, wiring, online sampler, `--league-port` listener |
| `cli.rs`, `help.txt` | argparse flags | ported (help text is Python's `--help` at 80 columns) |
| `http.rs` | `BaseHTTPRequestHandler`, `_length`, `_raw_body`, `_chunk_size`, `_too_large` | ported, see "HTTP layer" |
| `handler.rs` | `make_handler` / `_dispatch`, `_user`, `_uploader`, `_server_key`, `_server_post`, `tunnel_lookup`, `main_server_dev` | ported |
| `listings.rs` | `lobbies_raw`, `players_raw`, `online_raw`, `lobby_listing`, `online_listing`, `status_of`, `status_now` | ported |
| `files.rs` | `_static`, `_player_page`, `_rosters`, `_rosters_info`, `_report`, `_desync_trace` | ported |
| `db.rs` | the shared connection + lock | ported (one `Mutex`, never held across `.await`) |
| `accounts.rs` | `Accounts`, `xuid_for` | ported (incl. Discord helpers, `link_main`, admin resets, `refused_names`, XUID collision refusal) |
| `friends.rs` | `Friends` | ported |
| `records.rs` | `Records`, ranks, `name_tag` | ported (incl. `admin_edit`, recount) |
| `presence.rs` | `Presence` | ported (`load` keeps only what the tunnel reads) |
| `chat.rs` | `GlobalChat` | ported |
| `release.rs` | `ReleaseGate`, `parse_version`, tunnelsplit's `PulledGate` (`ReleaseGate::pulled`) | ported |
| `restart.rs` | `RestartWarning` | ported |
| `ratelimit.rs` | `RateLimit` | ported |
| `namefilter.rs` | `namefilter.py` | ported |
| `py.rs`, `pyjson.rs` | Python semantics: `str()`, `int()`, `round()`, float repr, `json.dumps` defaults, `unquote`, `parse_qsl` | helpers |
| `spectate.rs` | `Observers`, `SlotObservers`, `RemoteSpectate`, `RinkFeed`, `clean_batch` | ported (one `Observers` covers both Python classes) |
| `tunnel.rs` | `Tunnel` (UDP), `invite_what`, `_hears` | ported, see "Game tunnel" |
| `tunnelsplit.rs` | `TunnelClient`, `TunnelServer`, `ApiLink`, `_control_handler` | ported, see "Game tunnel" |
| `telemetry.rs` | `telemetry.py` | ported (on by default, as Python) |
| `ticklogs.rs` | `ticklogs.py` | ported |
| `discord_auth.rs` | `DiscordAuth`, `discord_page` | seam (`discord_page` ported) |
| `discord_pictures.rs` | `DiscordPictures` | seam |
| `discordbot.rs` | `discordbot.py` `DiscordBot` | seam |
| `admin.rs` | `AdminList`, `AdminDashboard` | schema, `is_admin`, `now`, `sample` ported; `route` is a seam |
| `cards.rs` | `PlayerCards` | `summary` ported; drawing is a seam |
| `gmconnected.rs` | `gmconnected.py` | seam |

## Seam contracts

Each seam can be filled without touching other modules. Constructors that return `Option` return `None`
until the module is ported. `main.rs` logs a warning when a configured feature is not ported yet.

- **Tunnel / TunnelClient / TunnelServer**: ported, see "Game tunnel" below.
- **Observers / RinkFeed / Telemetry / TickLogs**: ported, see "Spectating and telemetry" below.
- **DiscordAuth** (`discord_auth.rs`): `start`, `poll`, `callback(state)`, `confirm(state, answer, cookie)`,
  `take_reset`. `handler.rs` already renders the page with Python's headers and cookie.
  - `callback` also needs the `code` and `error` query values. Pass the parsed query instead of `state`.
  - Account changes go through the ported `Accounts` Discord helpers.
- **DiscordPictures** (`discord_pictures.rs`): `poke(uid)` is called from `/api/me`. Add the refresh task.
- **DiscordBot** (`discordbot.rs`): `handle(sig, ts, raw) -> (status, json)`, already routed. `setup` retries
  every 30 s.
- **AdminDashboard::route** (`admin.rs`): `(method, path, query, body, admin_name) -> (status, json)`. The
  router has already checked `is_admin`. `Records::admin_edit`, `Accounts::{set_role, set_verified,
  admin_reset_username, admin_reset_avatar}`, `RestartWarning::set` and `Friends::forget_names` are
  ported.
- **PlayerCards** (`cards.rs`): add `png(name)` and `version(profile)`, then make `enabled()` true.
  - Wire `/og/player/<name>.png` in `handler::route`. Answer `Cache-Control: public, max-age=600`.
  - Add the og:image tags in `files::player_page`.
  - At most 2 drawn at once; 503 "busy; try again in a minute" after a 10 s wait.
- **GmConnected** (`gmconnected.rs`): route `/nhl16_hm/...` first in `handler::route`, as Python does.
  - Call `identify_request` before reading the body (401 "not signed in"). The body limit is 16 MB.
  - Answer compact JSON with `ensure_ascii=False`.
  - The persona is `Accounts::xuid(username)`. `status_of` and `tunnel_lookup` already call `in_league`,
    `league_mates` and `note_invite`.

## HTTP layer

`http.rs` is a small HTTP/1.x server on tokio. hyper would answer some malformed requests itself, with
other codes and bodies. These match Python:

- Python's HTML error page for 400/414/431/501/505, sent without a status line when the version wasn't
  parsed yet (HTTP/0.9, as Python does).
- 501 for methods other than GET/POST/DELETE, including HEAD.
- 400 "bad Content-Length" / "bad chunk size", then the connection closes (also when a refusing route's
  drain finds it).
- 413 after draining up to 1 MB.
- 60 s timeout on every read and write.

It differs from Python in these ways:

- An HTTP/1.1 client keeps its connection (keep-alive), and answers say HTTP/1.1. Python answers HTTP/1.0
  and closes after each request. The connection closes when a body wasn't read to its end, after a 413
  or 400 framing error, or when the client asks.
- `Server: nhl-matchserver/1` (Python adds `Python/3.x`).
- `Expect: 100-continue` gets a `100 Continue` (Python ignores it, so curl waits 1 s).
- A 2-word `GET /path` (HTTP/0.9) gets a normal HTTP/1.0 answer; Python sends the body alone.
- `Body::Stream` (the rink's server-sent events): the head without Content-Length, then each piece as
  `Chunks::next` gives it (60 s to write each), then the connection closes. A client hanging up ends
  the stream at once (Python notices at its next write, up to 15 s later).
- The connection's read buffer is 4 KB (a held long-poll or stream keeps it).

## Game tunnel

`tunnel.rs` is `class Tunnel` (packet kinds 1-15, the XUID holder rules, limits, sweep, voice) as
`UdpTunnel`. `--role all` binds it at startup and starts it once `App` exists (`App` implements
`tunnel::Lookups`: tickets, friends, GM Connected through `App::gmc`, the release gate). `--role tunnel`
(`tunnelsplit::run_tunnel`) gives it `ApiLink` as its `Lookups`, a `Presence` loaded every 2 s from the
api, `ReleaseGate::pulled()`, and a control HTTP. `--role api` uses `TunnelClient`.

Threads, not tokio, on the UDP side: one thread does a blocking `recv_from` and handles the datagram
right there, so nothing sits between the kernel and the forwarding (no wakeup of another task, no
channel). Each datagram takes the state lock once, writes its answer into two buffers the thread reuses
(the bytes and the endpoints to send them to), lets go of the lock, then sends. DATA and VOICE allocate
nothing per packet; no lock is held across a send or a lookup. Lookups run after the lock is let go:
inline (`--role all`, as Python: a ticket is checked before WELCOME goes out) or on 4 lookup threads
(`--role tunnel`, bounded by `TUNNEL_MAX_PENDING` / `TUNNEL_PENDING_EACH`). The control HTTP is a
thread per connection (HTTP/1.0, closed after the answer, as Python's `BaseHTTPRequestHandler`).

Differences from Python:

- A verified game's XUID is stored when its ticket is checked; Python asks `Accounts.xuid(name)` again
  (once per voice frame). The same number, unless a tunnel process missed a rename's `/renamed`.
- A lookup that fails in `--role all` (a database error) still lets WELCOME go out; Python's exception
  ends the datagram before it.
- A panic in one datagram or lookup is logged and the tunnel goes on (Python's `except Exception`); a
  lock its holder panicked in stays usable.
- VOICE-JOIN under a game id the player's Blaze game can't be sent as (0, negative, past u64) answers
  status 2; Python's `struct.pack` raises and answers nothing. A roster lists at most 255 players.
- Control HTTP: at most 64 connections at once (past it a connection is closed unanswered), request
  head at most 64 KiB, a negative `Content-Length` is 400 "bad body" (Python reads to the end), and
  methods other than GET/POST get a JSON 501 (Python's HTML page).
- `Presence::load` reads a snapshot leniently (a malformed slot or game is skipped; Python fails the
  whole pull and keeps the old copy). `TunnelClient` reads a tunnel state missing a key as empty
  (Python's request 500s).
- `ApiLink` and `TunnelClient` keep connections open between calls (ureq's pool); `TunnelClient`'s
  calls run in `block_in_place` so a slow tunnel doesn't stall other requests on that tokio worker.

## Spectating and telemetry

- `Observers`: a poll thread per Blaze slot (ureq, 5 s timeout, at most 16 MB read), every
  `WATCHERS_POLL` 5 s while `Presence::any_games` (that slot's, with slots); a list older than 20 s is
  dropped; with slots, `can_watch` is false on a draining slot.
- `RinkFeed`: batches are checked by `clean_batch`, encoded once as their whole event and kept 90 per
  game (64 games, idle after 90 s). A stream is a `RinkStream` (`http::Chunks`) on the connection's own
  task: it sleeps on its game's `Notify` until a batch, its due time (the game's spectator delay) or the
  15 s heartbeat; 4 h at most; 200 streams, 8 per viewer address (`_ip`).
- `Telemetry`: JSONL lines are written as `json.dumps(o, separators=(",", ":"))` (`telemetry::compact`),
  byte for byte Python's on Linux. The day's file is kept open (Python opens it per write).
- `TickLogs`: a bad or missing `--node-keys` file stops the server, without echoing the line.

Deviations from Python, all on inputs no sender produces:

- Integers past 64 bits read as floats (serde_json): such a `game`/`ts`/`slot`/`t` is refused, and a
  bare `-0` is stored as `-0.0`. Python keeps them exact.
- A body with NaN/Infinity is invalid JSON: Python reads a rink batch or netstats with them (and drops
  the values); here they are 400. Telemetry lines with them are refused in both.
- Python answers 500 (TypeError) for a telemetry line whose `kind` is a list or object and a rink sample
  whose `players` is a number; both are refused here (rejected / 400).
- `?offset=` of 2^63 or more on `/api/ticklog` is 400 here (Python: 403, or 500 past 2^64).
- Python on Windows writes the JSONL files with CRLF (text mode); here always LF, as Python on Linux.
