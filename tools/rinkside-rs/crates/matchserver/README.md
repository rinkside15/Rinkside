# rinkside-match

A drop-in Rust port of the match server, `tools/matchserver/matchserver.py`. It takes the same flags,
answers the same routes with the same JSON, and uses the same SQLite file. The Python source is the spec;
`documentation/servers/matchserver.md` describes it.

Build and run (from `tools/rinkside-rs`; don't build the whole workspace, it has Tauri apps):

    cargo build --release -p rinkside-match
    target/release/rinkside-match --db matchserver.db --http-port 8470

The website files are read from `RINKSIDE_WEB_ROOT`, else `web/` beside the executable, else
`../../../matchserver/web` from the executable (the repo layout of a `target/release` build). The share
cards need `fonts/` and `rinkside.png` there; without them cards are off (as Python without Pillow).

The same build makes `rinkside-bot`, `discordbot.py` as its own service (the `nhl-bot` unit) with the
same flags: `rinkside-bot --match-server http://127.0.0.1:8470 --db matchserver.db --port 8475
--public-url https://<server> --discord-client-id <id> --discord-bot-token-file <file>`. It shares
`discordbot.rs`, `py.rs`, `pyjson.rs` and `log.rs` with the server through `#[path]` modules, so those
four files may use nothing else of the crate.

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
| `presence.rs` | `Presence` | ported (no `load`: that is the tunnel process's) |
| `chat.rs` | `GlobalChat` | ported |
| `release.rs` | `ReleaseGate`, `parse_version` | ported |
| `restart.rs` | `RestartWarning` | ported |
| `ratelimit.rs` | `RateLimit` | ported |
| `namefilter.rs` | `namefilter.py` | ported |
| `py.rs`, `pyjson.rs` | Python semantics: `str()`, `int()`, `round()`, float repr, `json.dumps` defaults, `unquote`, `parse_qsl` | helpers |
| `spectate.rs` | `RemoteSpectate` / `Observers`, `SlotObservers`, `RinkFeed` | `RemoteSpectate` ported; the others are seams |
| `tunnel.rs` | `Tunnel` (UDP) | seam: trait `Tunnel` + `NoTunnel` |
| `tunnelsplit.rs` | `TunnelClient` / `TunnelServer`, `ApiLink`, `PulledGate` | seam |
| `telemetry.rs` | `telemetry.py` | seam |
| `ticklogs.rs` | `ticklogs.py` | seam |
| `discord_auth.rs` | `DiscordAuth`, `discord_page`, `discord_confirm_page` | ported |
| `discord_pictures.rs` | `DiscordPictures` | ported (a thread) |
| `discordbot.rs` | `discordbot.py` `DiscordBot`, Ed25519 | ported (`ed25519-dalek`'s RFC 8032 check) |
| `discordbot_local.rs` | `LocalBotData` | ported, plus `status()` (see Deviations) |
| `bin/rinkside-bot.rs` | `discordbot.py` `RemoteBotData`, `main` | ported |
| `admin.rs` | `AdminList`, `AdminDashboard` | ported |
| `cards.rs` | `PlayerCards` | ported (tiny-skia, ab_glyph, png instead of Pillow) |
| `gmconnected.rs` | `gmconnected.py` | seam |

## Seam contracts

Each seam can be filled without touching other modules. Constructors that return `Option` return `None`
until the module is ported. `main.rs` logs a warning when a configured feature is not ported yet.

- **Tunnel** (`tunnel.rs`, `--role all`): implement `trait Tunnel` (`online_users`, `online_count`,
  `online(xuid)`, `verify(xuid, ip)`, `outdated_users`, `renamed`) on a UDP task bound to
  `--host:--tunnel-port`, and swap it for `NoTunnel` in `main.rs`.
  - Inputs: `Arc<Accounts>` (`ticket_info`, `xuid`), `Friends` (`listing`, `user_for_xuid`,
    `are_friends`), `Arc<Presence>` (`game_players`, `game_playing`, `game_of`, `room_mates`, `get`),
    `ReleaseGate::current` when `--updates` is set, and GM Connected `league_mates` / `note_invite`.
  - Spec (post fix pass): `MAX_DATAGRAM` 2048, `TUNNEL_PER_IP` 32, `TUNNEL_PROBES` 64, DATA only from a
    verified endpoint, unverified kinds 5/7/14 answered at once, `_sweep` every `TUNNEL_IDLE_TTL`, and
    the HELLO/verify XUID-takeover rules in matchserver.md.
  - Python binds the UDP port at startup; `NoTunnel` binds nothing.
- **TunnelClient** (`tunnelsplit.rs`, `--role api`): the same trait, over the tunnels' control HTTP
  (`GET /state`, `GET /verify`, `POST /renamed`, `X-Server-Key`). Cache `STATE_TTL` 1 s, stamped after the
  fetch; a silent tunnel counts for `TUNNEL_ONLINE_TTL`.
- **TunnelServer** (`--role tunnel`): `main.rs` refuses to start it. Add a branch there. It needs no
  database; it uses the api's `/api/server/tunnel` ops (already served by `handler::tunnel_lookup`).
- **Observers / SlotObservers / RinkFeed** (`spectate.rs`): make `enabled()` true when configured, and
  fill `watchable` and `live`. For the rink, the router needs two routes added where the comment in
  `handler::route` stands (`POST /api/rink/<id>`, `GET /api/rink/<id>/stream`). The stream route also
  needs a streaming variant of `http::Body`, written chunk by chunk with a 60 s write timeout and the
  connection closed after it. Limits: 200 streams, `RINK_STREAMS_EACH` 8 per viewer address, body
  `RINK_MAX_BODY`.
- **Telemetry** (`telemetry.rs`): Python turns it on by default. The router already calls `max_body`,
  `ingest`, `netstats`, `admin`, `board`, `recent_quality`, and the lobby listing calls `quality` and
  `events`. Make `Telemetry::open` return `Some`.
- **TickLogs** (`ticklogs.rs`): `max_chunk`, `append(node, mac, uuid, offset, body) -> (status, json)`,
  already routed.
- **GmConnected** (`gmconnected.rs`): route `/nhl16_hm/...` first in `handler::route`, as Python does.
  - Call `identify_request` before reading the body (401 "not signed in"). The body limit is 16 MB.
  - Answer compact JSON with `ensure_ascii=False`.
  - The persona is `Accounts::xuid(username)`. `status_of` and `tunnel_lookup` already call `in_league`,
    `league_mates` and `note_invite`.

## Discord, admin and share cards

- Every Discord address is built from `--discord-api-base` (default `https://discord.com`), as Python's
  `main()` rewrites its class constants; `rinkside-bot` has no such flag, as `discordbot.py`.
- Blocking work runs under `tokio::task::block_in_place`: Discord's code exchange (`/auth/discord`), the
  confirm (a Discord sign-up hashes a password) and drawing a card. The picture refresh and the bot's
  `setup` (30 s retry) are plain threads.
- Cards: `png(records, name)`, cached 512 by lower-case name under `version(profile)`, 256 Discord
  pictures (`https://cdn.discordapp.com/` only, 4 s, 4 MB, a failed one retried after 10 min), 2 drawn at
  once and 503 "busy; try again in a minute" after a 10 s wait.

Deviations from Python, all deliberate:

- The in-process bot's `/status` answers from the server's own `/api/status`. Python's `LocalBotData` has
  no `status()`, so its in-process `/status` always says "Status unavailable".
- Cards are drawn with tiny-skia and ab_glyph: the same layout, size and content, not Pillow's bytes. Every
  shape is antialiased (Pillow's rounded rectangles aren't), text is unhinted with whole-pixel advances,
  and the name's glow is blurred premultiplied, so it is a little brighter.
- A Discord picture must be a PNG (Discord's `.png` addresses are), at most 4096 px a side. Pillow also
  reads JPEG, WebP and GIF.
- Cards are off when the fonts or the logo can't be read (Python fails each draw with a 500); a missing
  rank picture leaves that rank's card without its badge.
- A signed interaction whose JSON is not an object answers 500 `internal error` in both binaries (the
  Python service drops the connection); a `data` or `options` of the wrong type reads as empty. Only
  Discord can sign, so nobody else reaches these.
- `/api/admin/history?days=nan` is clamped to one hour (Python answers `"days": NaN` and no points).
- `rinkside-bot`: no argparse prefix abbreviations (`--match` for `--match-server`); methods other than POST
  answer 404 JSON (Python: 501 HTML except GET); at most 64 connections at once.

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
