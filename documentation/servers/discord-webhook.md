# Discord webhook: the chat and event log

The Rust match server (`rinkside-match --role api` or `all`) can post every chat line and the
servers' notable events to one Discord channel through a webhook, each as an embed. Nothing of it
goes to a database or a log file: the webhook is the only record. It is off unless a webhook URL is
configured. Only the Rust servers send it (production); the Python and C# servers (staging) do not.

## Turning it on

The URL is a secret (anyone holding it can post to the channel): keep it out of the repository.

- `--discord-webhook-file <file>`: a file holding the URL (as `--discord-secret-file`), or
- `RINKSIDE_DISCORD_WEBHOOK=<url>` in the service's environment.

In production the URL file is `/opt/nhl/discord-webhook.url` (owner `nhl`, mode 600):
`nhl-rust on match` (tools/deploy/rust_switch.sh) adds `--discord-webhook-file` to the Rust match
server's drop-in when that file exists. The Python match server has no webhook.

On start the server logs `discord webhook: on (discord.com)` (never the URL) or that it is off.
Blaze needs nothing new: it sends its events to the match server it already talks to
(`MatchServerUrl`, `MatchServerKey`), and the match server posts them.

## What is posted

| Embed | From | Where in the code |
|---|---|---|
| Global chat line (and lines refused because the player is chat-muted) | match server `/api/chat` | `handler.rs` |
| Game, room and club lobby chat lines, with the game id (and lines refused because the player is muted) | Blaze `sendMessage` | `blazeserver/src/components/messaging.rs` |
| New account (password or Discord), online sign-in (game ticket, with version and platform), Discord linked / unlinked | match server | `handler.rs`, `discord_auth.rs` |
| Sign-in refused on a banned machine | match server | `moderation.rs` |
| Every admin action: ban, unban, mute, unmute, role, verified, username and picture resets, match edits, restart warnings | match server | `admin.rs` `AdminDashboard::log` |
| Problem report and desync trace uploaded | match server `/api/reports`, `/api/desync` | `handler.rs` |
| Game result and forfeit (players, score, mode; once, a resend is not posted again; a forfeit inside the early-disconnect grace says voided) | match server `/api/server/results`, `/api/server/forfeit` | `handler.rs` |
| Game created, player joined, player left (with the reason), match started, game ended | Blaze | `blazeserver/src/state/games.rs` |
| Relay failure (a game's relay ended abnormally, node lost) | Blaze | `blazeserver/src/links/gameserver.rs` |
| Server started / stopping: match server, Blaze (with its slot); Blaze drain started / stopped / exiting | both | `main.rs`, `blazeserver/src/state/drain.rs` |

Every player embed names the RinkSide account and, when it has Discord linked, the Discord account
(`<@id>`, which shows as a clickable name and pings nobody, and the stored Discord name). Chat
from a game carries the game id.

## How it travels

- `crates/matchserver/src/webhook.rs`: one sender per process. `webhook::send(embed)` only queues
  (at most `MAX_QUEUED` embeds); a thread posts them, up to 10 embeds and 5800 characters a
  message, waiting up to a second to fill a message. It follows Discord's rate limits: after a
  message that leaves `X-RateLimit-Remaining: 0` it waits `X-RateLimit-Reset-After`, and on a 429
  it waits `retry_after` and sends the same message again.
- Blaze: `blazeserver/src/state/events.rs` queues its events (at most `MAX_QUEUED`) and posts them
  each second to the match server's `POST /api/server/events` (`X-Server-Key`), a JSON
  `{"events": [...]}`. The match server looks up each player's Discord link and posts the embeds.

## Ways it can fail, and what the code does about each

Written before the code (AGENTS.md); each has a check in the E2E run below.

1. No URL configured: nothing is queued and no thread starts; Blaze's events are answered and dropped.
2. Discord slow or down: requests never wait on it, only on a queue push; a failed post is retried
   (3 tries, 2, 4 and 8 s apart), then dropped with a warning.
3. Rate limited (429): wait `retry_after`, resend the same message; order is kept and nothing is lost.
4. A burst larger than the queue: new embeds are dropped and counted; the next message starts with
   an embed saying how many were dropped.
5. Embed limits (4096 description, 256 title, 1024 field value, 25 fields, 10 embeds and 6000
   characters a message): texts are cut and messages split before sending, so Discord never
   refuses a message for size (a refused message would lose all its embeds).
6. Players' text: chat cannot ping (`allowed_mentions` is empty and mentions in it are escaped),
   and Markdown in it is escaped, so it shows as typed.
7. A deleted or wrong webhook (401, 403, 404): the message is dropped and a warning logged at most
   once a minute, so a dead webhook does not flood the log.
8. Stopping the server: on Ctrl-C or SIGTERM it queues its "stopping" embed and sends what is
   queued for at most 3 s before it exits.
9. Blaze cannot reach the match server: its queue is bounded (drops are counted and reported in
   the next batch) and pushing never blocks a game thread (the game lock is held for a queue push only).
10. The URL leaking: it is never logged, only its host.
11. The Discord lookup failing: the embed is sent without the Discord field.
12. An older match server without `/api/server/events` (404): Blaze drops the batch and warns once.

## Checking it

`py scripts/e2e/discord_webhook_e2e.py --exe tools/rinkside-rs/target/release/rinkside-match.exe --out out/webhook-e2e`
runs `rinkside-match` against a stand-in Discord on loopback (in the same script: it answers
429s on chosen messages and empties the rate-limit bucket every 4th message) and drives sign-up,
Discord-less and Discord-linked global chat, an admin mute and the refused line after it, a
problem report, a game result and its resend (posted once), Blaze's event batch (with and
without the server key, an unknown kind skipped), a 300-line burst through the rate limits and
two 429s (every line once, in order), the size and mention rules on every message, a dead
webhook (one warning) and the URL's token staying out of the log. It leaves `summary.txt`,
`posts.json` (every message the stand-in received) and `match.log` in `--out`, and exits 0 when
every check passed.

Blaze's side is in the Blaze conformance run (`rinkside-blaze-harness conformance`): the fake
match server records the event batches and checks the game's creation, a delivered chat line
with its sender, xuid and game id, a muted line marked blocked, a line the 400 ms limit dropped
staying out, the match start, the host leaving and the game's end.

Not checked by a rig: SIGTERM (Linux only; on Windows the servers stop with Ctrl-C).
