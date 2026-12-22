# Spectating

Spectating is part of the running game. Nobody starts a separate copy of the game to watch.

- **In the game (contract C8).** The game's online lobby lists matches in progress as live. Joining one makes you a spectator inside your own game. The game and server agents write this part: `online/client/observer*`, the Blaze server and the relay.
- **From the website (contract C10).** Press **Watch** on a live game, and your open game joins it as a spectator by itself, by the same in-game path.
- **On the website.** Each live game shows how many people are watching it and, when a volunteer or an operator supplies motion, a live 3D rink under **Watch in 3D**.

Spectating is live: there is no delay (Blaze sends 0 s). Team Play, Versus, HUT and full 12-player lobbies can be watched (observer spec 6.7). What the spectator sees in the game's menus and HUD is in [spectate-ui.md](spectate-ui.md); the ordered first-run checks for everything are in [spectating-test-plan.md](spectating-test-plan.md).

Nothing here has been run yet. See "Not verified" at the end.

## For viewers

### Watch in the game

1. Start the game the usual way from the RinkSide launcher and go online.
2. Open **Online > Lobby**, then the lobby for the game's mode (Team Play, Versus...).
3. Matches in progress are listed as live. Pick one to watch it.

The website's cards for watchable games say the same thing ("Watch it in your game: Online > Lobby > ... lobby, then pick this match.") and show how many people are watching.

### Watch from the website

1. Sign in on the website, with the same account as in the RinkSide launcher.
2. Press **Watch** on a live game. Only games the in-game lobby can show have the button.
3. Your game, open and online, joins the match by itself. Keep the page open and it says how it went:

| The page says | Meaning |
|---|---|
| Your game is joiningâ€¦ | Your game took the request and is joining. |
| Open RinkSide to watch: it will join within a minute. | Your game hasn't checked in lately. Start it from the launcher and go online: it picks the request up if that happens within a minute. |
| Joined: enjoy the match. | You're watching. |
| You're in a match: finish it first. | Your game is playing a match, so it didn't leave it. |
| Couldn't join: go online in your game, then press Watch again. | Your game is open but not online. |
| Couldn't join. | The join failed, or a minute passed with no answer. |

Not signed in, Watch offers sign-in and shows the in-game way instead.

How it works:

1. The website calls `POST /api/spectate {"gameId"}` with your website session. The match server keeps one request per account for 60 s.
2. Your game waits on the match server for it with a long-poll (`GET /api/spectate/pending?wait=25`, with the account token the launcher gave it; `online/client/spectating/spectate_remote.cpp`). The server holds the request up to 25 s and answers the moment a Watch comes, so an open game costs about 2 requests a minute. After a failure the game waits 5 s, doubling up to 2 minutes.
3. It hands a request to the in-game join (`nhl::observer::RequestSpectate`, contract C9) and reports back with `POST /api/spectate/ack`.
4. The website asks `GET /api/spectate/status` every 2 s, for up to a minute.

### Live rink on the website

Press **Live rink** on a game that has one. A rink drawn from above shows:

- the home team in blue;
- the away team in red;
- the puck in black (white in the dark theme).

Above it are the score, period and clock. Only games an operator runs a rink copy for have the button (see below).

## For operators

### Match server (`online/matchserver/matchserver.py`)

| Setting | Environment fallback | What it does |
|---|---|---|
| `--blaze-api http://<host>:<ApiServerPort>/<ApiServerIdentifier>` | `RINKSIDE_BLAZE_API` | The Blaze server's API, e.g. `http://127.0.0.1:8082/nhl14`. |
| `--observer-key-file <file>` | `RINKSIDE_OBSERVER_KEY` | The Blaze server's `ObserverKey`. With this key and `--blaze-api`, the match server reads the watchable games every 5 s (`GET <blaze api>/spectatable`), with their mode and spectators, but only while Blaze's presence report lists a game. The website's Watch needs it. |
| `--rink-key-file <file>` | `RINKSIDE_RINK_KEY` | The key rink copies post with. The live rink is on only with it. |

Routes (the module docstring has the full list):

- `GET /api/lobbies` gives each game `"watchable": true|false` and `"watchers": ["@Observer1", ...]` when the list is on. With a rink key it also gives `"rink": true|false`. The website shows Watch and the in-game how-to line only on watchable games.
- `POST /api/spectate`, `GET /api/spectate/pending`, `POST /api/spectate/ack` and `GET /api/spectate/status`: the website's Watch, above.
  - All four take the account's sign-in token.
  - At most 10 presses per account every 5 minutes (`SPECTATES_PER_ACCOUNT`, `SPECTATE_WINDOW`).
  - `pending?wait=N` is held up to 25 s (`SPECTATE_HOLD`). At most 400 polls are held at once (`SPECTATE_MAX_HELD`); past that the server answers 204 at once and the game waits 5 s before asking again.
  - Requests live in memory, so a restart drops them.
- `POST /api/rink/<gameId>` (header `X-Rink-Key`) takes two batches per second.
  - The server keeps the last 180 batches per game and checks every field.
  - Up to 64 games at once.
- `GET /api/rink/<gameId>/stream` serves server-sent events.
  - One event per batch, sent once the configured spectator delay has elapsed.
  - A `: keepalive` comment every 15 s.
  - An `end` event once the game has gone quiet for 90 s.
  - At most 200 streams at once, each on its own server thread.
  - The server encodes each batch once and writes the same bytes to every viewer. Between batches and heartbeats a stream's thread sleeps on its game's wake-up, so an idle viewer costs no CPU.

Behind Caddy, neither route needs an extra setting. Caddy flushes `text/event-stream` responses at once, and by default has no read timeout that would cut a 25 s long-poll.

### Load on a small server

The match server shares a 2-core host with Blaze, the website and the relays, so the spectating paths keep their work small:

| Path | What it costs |
|---|---|
| An open, online game waiting for a Watch | One held request every 25 s, about 2 a minute, instead of 20 with a 3 s poll. A held request is a sleeping thread: no CPU. |
| Signed-in requests (the long-poll, the website) | The sign-in is looked up in the database at most once a minute per token (`AUTH_CACHE_TTL`); otherwise a SHA-256 and a dictionary lookup. Signing out, a password change and a rename drop it at once. |
| `GET /api/lobbies` (every visitor, every 15 s) | Built at most once a second and sent to everyone as the same bytes (`LOBBIES_CACHE_TTL`). A presence, live-score or telemetry post rebuilds it at once. |
| Live rink viewers | One JSON encoding per batch however many watch; a viewer's thread wakes only for its own game's batches and heartbeats, instead of 4 times a second. |
| The spectatable poll | Every 5 s while Blaze lists a game; nothing when no game is on. |
| A website tab | No timers while hidden: the lobby and who's-online refreshes, the Watch status checks and the rink all pause, and resume when the tab is shown. The Watch status checks run only while a request is pending, and stop on a final answer. |

### Blaze server

`ObserverKey` in `zamboni-config.yml`, the same secret as the match server's observer key. The relay host also needs `NHL_DEDICATED_OBSERVER_KEY` set to it (observer spec, section 2).

### Virtual spectator with no observer PC

**Watch in 3D** opens a browser camera. A participating game supplies structured puck and player motion, period, score and clock. Spectators never receive a game window, chat, sound or voice. This does not consume a Blaze observer slot or simulate gameplay on the server. The browser renders the reconstruction locally. The native **Watch** action is separate.

- Deploy the updated Blaze API (Rust or C#) and Rust match server. Configure the existing private Blaze URL and observer key and set `RINKSIDE_BROADCAST=1` on the Rust match server. Restart the server to apply. No fixed rink key, MediaMTX, video ports, GPU or operator game is required. The Python server still supports the operator path below.
- In General settings, **Share match motion for 3D spectators** defaults off. The new preference `share_rink_motion` is independent of any old video settings. A corner indicator shows when the player is the active source. Turning sharing off or leaving clears the upload target immediately.
- Volunteers in a game report frame rate, worst frame time and server ping about every two seconds via authenticated `POST /api/rink/report`. The match server checks the private Blaze player list. A viewer opening the event stream triggers election. A single game-scoped key authorizes uploads while watched. The first batch can take several seconds. The server checks membership again on upload and filters sample fields. Once the last stream closes, uploads are rejected and the next report clears the role.
- The selected client steps down after two checks with a frame rate drop over 10%, a ping increase over 50 ms or frames longer than 100 ms. Severe degradation triggers on the first check. The server benches a degraded source for five minutes. Reports expire after six seconds. A source still checking in but missing motion for six seconds is benched for 30 seconds. Another eligible client can take over on the same browser stream. Use the operator path as an alternative on deployments without volunteers.
- From the repository root, run `cargo build --manifest-path online/rust/Cargo.toml -p rinkside-match` and `python tools/e2e/virtual_rink.py online/rust/target/debug/rinkside-match.exe`. This runs an isolated Rust server with synthetic Blaze and players. It verifies election, authorization, idle behavior, handoff, stalled uploads and cooldown. Results go to `out/virtual-rink/report.json`. No game is started.

### The rink feed: `tools/e2e/rink_observer.ps1`

The website's rink comes from copies of the game that the operator runs. Players never see or start them.

Each copy:

- uses the internal observer mode (`NHL_OBSERVER=1` set at launch, below);
- watches one match;
- posts the motion it sees (`online/client/spectating/rink_feed.cpp`).

Run the script on a Windows PC that has the game installed and a GPU. Every copy renders the game; there is no headless observer yet. The copies can't run on the 2-core server that hosts the match server, Blaze and the relays: run them on a separate gaming PC. Only their half-second motion batches reach the server.

`-BlazeApi` must be `https://` or a loopback address. Reach the server's Blaze API through an SSH tunnel: `ssh -N -L 8082:127.0.0.1:8082 <user>@<server>`.

```powershell
$env:RINKSIDE_OBSERVER_KEY = "<ObserverKey>"
$env:RINKSIDE_RINK_KEY = "<rink key>"
powershell -File tools\e2e\rink_observer.ps1 -Game "C:\Games\NHL Legacy\nhllegacy.exe" `
  -MatchServer https://example.org -BlazeApi http://127.0.0.1:8082/nhl14 -BlazeHost 192.0.2.1
```

What the script does:

- Every 15 s it reads `/api/lobbies`.
- For each game being played that has no copy yet, it mints an observer straight from Blaze (`POST <blaze api>/observers`, internal) and starts a copy with the feed on.
- It stops a copy two minutes after its game leaves the list.
- It stops itself and every copy after `-Hours` (default 12).

Each copy binds the game's fixed ports, so one PC runs one copy at a time. To run more, pass `-BindIps "192.0.2.10,192.0.2.11"`: one copy per listed address, each set as that copy's `NHL_ONLINE_IP`.

### Internal observer mode (test rig and rink feed only)

`NHL_OBSERVER=1` set at launch makes a copy of the game a hidden observer of one match. It is not how players watch: they use the in-game lobby. Only the test rig (`otp_match.ps1 -Observer`) and `rink_observer.ps1` set it.

| Variable | Value |
|---|---|
| `NHL_OBSERVER` | `1` |
| `NHL_OBSERVER_TOKEN` | the minted token, `<gameId>:<expiry>:<mac>:<name>` |
| `NHL_OBSERVER_STREAM` | the relay, `<host>:<port>` |
| `NHL_OBSERVER_MODE` | `teamplay`, `versus` or `hut` |
| `NHL_PROFILE_NAME` | the observer name, `@Observer<n>` |
| `NHL_ONLINE`, `NHL_ONLINE_SERVER` | `1` and the Blaze host |
| `NHL_RINK_FEED` | the match server's base URL; turns the rink feed on |
| `NHL_RINK_FEED_KEY` | the rink key |
| `NHL_RINK_FEED_SCALE` | multiplies every coordinate (default 1). Set it to 0.3048 if the game turns out to use feet. |

### The rink batch (contract C6)

The observer samples at 20 Hz and sends ten samples per request. For example, a shortened batch with one player looks like this.

```json
{"t": 123456, "hz": 20, "samples": [
  {"puck": [1.5, 0.04, -2], "velocity": [3, 0, 1],
   "players": [[0, 7, 1, -2]], "poses": [[0, 2, 0, 1, 0, 0, 0, 1, 0, 1]],
   "score": [2, 1], "period": 2, "clock": 754.0}
]}
```

- The game's goal lines run across world Z at ±27.13 metres. The observer rotates positions and velocities to web coordinates `[world Z, world Y, -world X]`, with X along the rink and Y up. The default scale is one.
- `players` keeps the original four fields `[side, index, x, z]`. Home is 0 and away is 1. The stable object index within a team is 0–19, unrelated to the sweater number. Match the seven active TeamStrategy slots per side (+0x1A8) against the object table. The website filters positions outside the rounded boards.
- `poses` has one row per player in the same order. Each contains elevation, three velocity components, the original trajectory quaternion (x, y, z, w), goalie flag and height scale. `velocity` is the puck velocity. Each transform and velocity is copied together from a validated trajectory body on the observer thread. Different objects can be a tick apart. Neither addresses nor player names are sent.
- Both servers validate the numeric extensions before forwarding them. Both are optional. The renderer can infer direction from travel when an older producer omits poses. Deploy the updated producer to get the corrected axes.
- `score` is home then away. Score, period and seconds remaining are null when unavailable. `t` is the observer's simulation tick. The viewer drops late HTTP batches and resynchronizes after a stream gap.

### Browser renderer and verification

`online/matchserver/web/arena.js` loads only when a visitor opens the rink. The browser interpolates positions between consecutive samples at display rate. Orientations come from the model's forward axis rotated by the observed quaternion. The skater stride, goalie saves, arm and stick motion are procedural. The arena and uniforms are original web models with team colours, not game assets. There is no video, per-joint skeleton, direct stick transform or arena mesh in the feed.

Deploy the web directory together with the matching server and motion source. The existing delay and viewer limits apply. Games with neither a volunteer nor an operator have no web camera. The existing Watch button continues to launch in-game spectating. A browser without WebGL2 gets a top view. Hidden tabs release their stream and reconnect on return.

From the repo root with Node, Python and Chrome, run the following PowerShell commands to exercise the real Python ingest and browser playback using simulated movement. This writes camera, mobile and fallback screenshots in `out/arena-preview`. No game instance or credentials are needed.

```powershell
npm install --prefix out/arena-dev --ignore-scripts playwright-core@1.56.1
$env:NODE_PATH = (Resolve-Path out/arena-dev/node_modules).Path
node tools/e2e/arena_web.cjs
```

The browser module `three-r180.js` is a self-hosted subset of Three.js 0.180.0 with its MIT license. To regenerate it install `three@0.180.0` and `esbuild@0.25.12` in `out/arena-dev`. Save the following exports as `out/arena-dev/core.js`.

```js
export { WebGLRenderer, Color, Scene, PerspectiveCamera, Fog, HemisphereLight, DirectionalLight, Mesh, InstancedMesh, MeshStandardMaterial, MeshBasicMaterial, CanvasTexture, SRGBColorSpace, DoubleSide, RepeatWrapping, BoxGeometry, SphereGeometry, PlaneGeometry, CylinderGeometry, Vector3, BufferGeometry, Float32BufferAttribute, Shape, ShapeGeometry, Object3D, DynamicDrawUsage } from 'three';
export {LatheGeometry, Vector2, PCFSoftShadowMap,} from 'three';export {RoundedBoxGeometry} from 'three/addons/geometries/RoundedBoxGeometry.js';
```

Bundle with `esbuild out/arena-dev/core.js --bundle --format=esm --minify --legal-comments=none --outfile=out/arena-dev/core.min.js`. Preserve the MIT license comment from the package's LICENSE above the minified code when replacing the web module.

For live acceptance, verify the home and away ends, forward and backward skating, line changes, goalies and airborne puck against an authorized observer. The replay fixture cannot verify the live coordinate conventions or observer setup.
