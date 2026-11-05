# Spectating

Two ways to watch a game on the RinkSide server:

- **In the game.** A second copy of the game joins the match as a hidden observer and shows it with the engine, a few seconds behind live. The observer role itself is in `src/online/observer*` and the Blaze and relay sides (`docs/netcode-research/observer-spec.md`).
- **On the website.** A live 2D rink: the puck and every player from above, with the score and clock.

Nothing here has been run yet. See "Not verified" at the end.

## For viewers

### Watch in the game

1. Open the website's **Lobbies** section. Each game in **Games on now** has a **Watch in game** button and shows how many people are watching it.
2. Press **Watch in game**. The browser asks whether to open RinkSide; allow it.
3. The RinkSide launcher starts a copy of the game. It walks its own menus to the match, so there is nothing to press. You see the match 30 seconds behind live in ranked and club games, and 5 seconds behind in other games.

Nothing opens? You need the RinkSide launcher with the game installed. Install it, open it once (that registers the `rinkside://` links), then press Watch again.

The launcher's **Play** page has the same list under **WATCH A GAME**, with a **Watch** button per game.

The watching copy:

- uses its own save folder (`%APPDATA%\NHLLegacyOnline\saves\observer`), so it never touches your saves;
- signs in under the observer name the server gave it (`@Observer<n>`), never as your account;
- can run while you play in another copy.

### Live rink on the website

Press **Live rink** on a game that has one. A rink drawn from above shows the home team in blue, the away team in red and the puck in black (white in the dark theme). Above it are the score, period and clock. The rink runs as far behind live as the in-game view does. Only games an operator runs a rink copy for have the button (see below).

## For operators

### Match server (`tools/matchserver/matchserver.py`)

| Setting | Environment fallback | What it does |
|---|---|---|
| `--blaze-api http://<host>:<ApiServerPort>/<ApiServerIdentifier>` | `RINKSIDE_BLAZE_API` | The Blaze server's API, e.g. `http://127.0.0.1:8082/nhl14`. |
| `--observer-key-file <file>` | `RINKSIDE_OBSERVER_KEY` | The Blaze server's `ObserverKey`. Watching (the buttons, `/api/watch`, watcher lists) is on only with this key and `--blaze-api`. |
| `--rink-key-file <file>` | `RINKSIDE_RINK_KEY` | The key rink copies post with. The live rink is on only with it. |

Routes (the module docstring has the full list):

- `POST /api/watch {"player"}` returns `{"link", "delay", "gameId"}`.
  - It works only for a player the Blaze server's presence report shows in a game.
  - It allows 6 presses per address every 5 minutes (`WATCHES_PER_IP`, `WATCH_WINDOW`).
  - It turns the Blaze answers into plain messages: 404 not watchable, 409 ended, 403 spectators off, 429 full.
- `GET /api/lobbies` adds `"watchers": ["@Observer1", ...]` to each game, polled from Blaze every 5 s. With a rink key it also adds `"rink": true|false`.
- `POST /api/rink/<gameId>` (header `X-Rink-Key`) takes one batch a second.
  - The server keeps the last 90 batches per game and checks every field.
  - Up to 64 games at once.
- `GET /api/rink/<gameId>/stream` serves server-sent events.
  - One event per batch. Each batch is held back by the game's delay: the delay from a mint the server made, else 30 s.
  - A `: keepalive` comment every 15 s.
  - An `end` event once the game has gone quiet for 90 s.
  - At most 200 streams at once, each on its own server thread.

Behind Caddy, the SSE route needs no extra setting: Caddy flushes `text/event-stream` responses at once.

### Blaze server

`ObserverKey` in `zamboni-config.yml`, the same secret as the match server's observer key. The relay host also needs `NHL_DEDICATED_OBSERVER_KEY` set to it (observer spec, section 2).

### The rink feed: `scripts/rink_observer.ps1`

Run it on a Windows PC that has the game installed and a GPU. Every copy renders; there is no headless observer yet.

```powershell
$env:RINKSIDE_OBSERVER_KEY = "<ObserverKey>"
$env:RINKSIDE_RINK_KEY = "<rink key>"
powershell -File scripts\rink_observer.ps1 -Game "C:\Games\NHL Legacy\nhllegacy.exe" `
  -MatchServer https://example.org -BlazeApi http://192.0.2.1:8082/nhl14 -BlazeHost 192.0.2.1
```

What the script does:

- Every 15 s it reads `/api/lobbies`.
- For each game being played that has no copy yet, it mints an observer straight from Blaze and starts a copy with the feed on.
- It stops a copy two minutes after its game leaves the list.
- It stops itself and every copy after `-Hours` (default 12).

Each copy binds the game's fixed ports, so one PC runs one copy at a time. To run more, pass `-BindIps "192.0.2.10,192.0.2.11"`: one copy per listed address, each set as that copy's `NHL_ONLINE_IP`.

### Game environment

The launcher (`tools/launcher/watch.h`) sets these for a watching copy. `rink_observer.ps1` sets them too, plus the rink feed variables.

| Variable | Value |
|---|---|
| `NHL_OBSERVER` | `1` |
| `NHL_OBSERVER_TOKEN` | the minted token, `<gameId>:<expiry>:<mac>:<name>` |
| `NHL_OBSERVER_STREAM` | the relay, `<host>:<port>` |
| `NHL_OBSERVER_MODE` | `teamplay`, `versus` or `hut` |
| `NHL_PROFILE_NAME` | the observer name, `@Observer<n>` |
| `NHL_ONLINE`, `NHL_ONLINE_SERVER` | `1` and the Blaze host, as for playing online. A watching copy gets no `NHL_ONLINE_TUNNEL`, `NHL_ONLINE_TICKET` or `NHL_ACCOUNT_TOKEN`. |
| `NHL_RINK_FEED` | the match server's base URL; turns the rink feed on (`src/online/rink_feed.cpp`) |
| `NHL_RINK_FEED_KEY` | the rink key |
| `NHL_RINK_FEED_SCALE` | multiplies every coordinate (default 1). Set it to 0.3048 if the game turns out to use feet. |

### The launcher link

The link has this form:

```
rinkside://watch?name=<name>&token=<token>&stream=<host:port>&mode=<mode>
```

Each value is URL-encoded. The launcher registers the scheme under `HKCU\Software\Classes\rinkside` every time it starts, so the launcher that ran last owns it.

The launcher checks every field before it uses a link. When the stream host is not the launcher's own server (by name or by one of its addresses), it asks before it watches.

### The rink batch (contract C6)

```json
{"t": 123456, "hz": 10, "samples": [
  {"puck": [x, y, z], "players": [[side, num, x, y], ...], "score": [home, away], "period": 2, "clock": 754.0}, ...]}
```

- `side` is 0 for home (objects 0-19) and 1 for away (objects 20-39).
- `num` is the index within the team, 0-19. It is not the jersey number.
- A player's `x, y` are world x and z. The puck keeps world x, y (height) and z.
- `score`, `period` and `clock` come from the on-screen scoreboard (`src/live_score.cpp`). They are `null` until one shows.
  - `period`: 1-3, 4 for OT, 5 for 2OT.
  - `clock`: seconds left.
- `t` is the copy's own sim tick (AD +0xA8), not the relay tick. It only orders batches.

## Not verified (to check on the first run)

- The game's world units are metres, with x along the rink's length. The website draws a 61 x 26 m rink. If the dots crowd the centre or fall off the ice, set `NHL_RINK_FEED_SCALE`.
- Benched players stand outside the boards, so the website leaves them out.
- A watching copy needs neither the game tunnel nor a game ticket.
- The rink feed reads guest memory from its own thread, roughly 1,200 `ReadProcessMemory` calls a second. A sample can mix two ticks, which at worst is a display glitch.

## Contract changes

None.
