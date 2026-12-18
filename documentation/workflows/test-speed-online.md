# Faster two-copy online match runs

`tools\e2e\otp_match.ps1` runs two game copies against the local servers
(`tools\e2e\online_test.ps1`). Team Play is the default, and `-Versus` gives Online
Versus on the relay. It is the determinism test (the two copies' probe digests,
`tools\analysis\digest_compare.py`) and the Versus relay test (`NHL_VERSUS_REPEAT=1`).
A run used to take about 7 minutes. It now takes about 4.

## How to run

From the repo root, with the optimized build in `out\build\win-amd64-vk-opt` and
the Blaze server built (`dotnet build online\blazeserver\BlazeServer.csproj -c Debug`):

    powershell -ExecutionPolicy Bypass -File tools\e2e\otp_match.ps1 -Out <dir> -Env NHL_PROBE=1
    powershell -ExecutionPolicy Bypass -File tools\e2e\otp_match.ps1 -Out <dir> -Versus -Env NHL_PROBE=1,NHL_VERSUS_REPEAT=1
    py tools\analysis\digest_compare.py <dir>\p1_probe_digest_*.csv <dir>\p2_probe_digest_*.csv

`-Seconds <n>` sets the play time (default 60, was 180). The script prints one line
per step with its time. When a step does not happen in time, the run stops, both
copies take a `p<N>_99_stuck.png` screenshot, and the script exits 1.

The profiles in `out\online-local\p<N>\user` must have done the first run. A
profile that has not (an empty `user`) still gets the old blind first-run presses,
and those have never been run unattended. Copy a `user` folder from a checkout
that has played online instead. The same folder's `cache` keeps the Vulkan
pipelines: a warm run creates all 289 of them from storage within one second of
launch. The first run in a new checkout has to build them.

## What changed

- **Steps wait for log lines, not fixed times.** The old script paused for fixed
  times sized for the slowest case: 40 s of boot, 20 s of "connecting", 14-25 s
  per lobby screen. Each step now polls every 0.5 s for something the game or the
  Blaze server logs:

  | Step | Waits for |
  |---|---|
  | Title | the copy's draw count leaves the title's (~62, menus 85+); START every 3 s until then |
  | Sign-in, welcome, Community > Lobby > room | `PlayerN: logged in`, then that copy's own menu presses; then `PlayerN: joinRoom` for both |
  | Create, join | `Player1: createGame` / `resetDedicatedServer`, then `Player2: connection to Player2 CONNECTED` |
  | Sides, ready, lineups | `[dev-pad] mark lineups` on both copies (the end of their press sequence) |
  | Position Lock | `advanceGameState`; A again every 6 s, up to 6 times |
  | Load, intro | `All players are done loading`, then A every 2 s until `game N: play started` |
  | Play | `[dev-pad] mark done` |

  Presses inside one screen sequence keep the old fixed waits. The two copies go
  through the menus independently, each as soon as it has signed in.
- **The intro is skipped as soon as the game has loaded.** The puck now drops
  7 s after loading. Before, the skip came 25 s later, and play started 32 s
  after loading.
- **60 s of play by default** (see "What the checks need").
- **Versus: P2 waits 9 s before its join presses**, so it joins about 16 s after
  the session is created, as the old script did. Team Play joins 2 s after
  creation. This does not prevent the Versus failure below.
- **Known Versus failure (not caused by this script).** Some Versus runs stop at
  Position Lock: right after joining, P2 shows "This game session is no longer
  available" and leaves. It happened with P2 joining 9 s after creation (vs1) and
  16 s after (v-vs1, v-vs2), and with the old, unchanged script on the same build
  (v-old-vs1). The old script's four E3 Versus runs (an earlier build) all passed.
  P2's game log and the Blaze and relay traffic match a passing run up to the dialog.
  The cause is not known. Re-run when it happens.

## Numbers

These are whole runs on an i7-8700K, from taking the lock to the end of cleanup.
They include starting the servers and both copies, and stopping them.

| Run | Mode | Play | Total | CPU load before | Digests |
|---|---|---|---|---|---|
| before: e2/a3 (`exp` worktree, same scripts) | Team Play | 180 s | **430 s** | n/a | identical from index 52 |
| before: e3/on1 (`exp`, same scripts) | Versus, repeat on | 120 s | 372 s (~432 s at 180 s of play) | n/a | identical from index 51 |
| new-tp1 | Team Play | 60 s | **236 s** | 15 % | identical from index 51 |
| new-tp2 | Team Play | 60 s | **233 s** | 59 % (see note) | identical from index 50 |
| tick-tp1 (an experiment build, see below) | Team Play | 60 s | 235 s | 19 % | identical on every tick |
| new-vs1 | Versus, repeat on | | failed at 191 s | 38 % | none: P2 lost the session (known failure above) |
| new-vs2 | Versus, repeat on | 60 s | **239 s** | 32 % | identical from index 50 |
| new-vs3 | Versus, repeat on | 60 s | **238 s** | 46 % | identical from index 52 |

"Identical from index N" means the only differing row is each copy's first digest
row (the puck's start value), as in every E2 run. Results are in
`D:\rinkside-wt\ts-online\results\<run>`. Each run held both the build and the game
lock. The CPU load column is one sample taken just before the run, and other work
on the PC can make it high. The step times barely moved between runs, so the
load did not change the totals much.

Where the time goes, in seconds from the Blaze server's start (the script starts
the servers and copies about 6 s before that):

| Milestone | before TP (a3) | before VS (on1) | new TP (new-tp1) | new VS (new-vs2) |
|---|---|---|---|---|
| signed in (P1 / P2) | 79 / 85 | 79 / 85 | 81 / 81 | 81 / 81 |
| both in the room | 111 | 109 | 106 | 104 |
| session created | 123 | 123 | 117 | 116 |
| P2 joined | 139 | 139 | 126 | 132 |
| left the lobby (advanceGameState) | 190 | 190 | 150 | 150 |
| all loaded | 195 | 198 | 156 | 159 |
| puck dropped | 228 | 230 | 163 | 166 |
| end of the run | ~424 (180 s play) | ~366 (120 s play) | ~230 | ~233 |

## What the checks need

- **Determinism (digests).** E2 found the copies identical over 195 s of play in
  every clean run. Each digest row is one 30 Hz A tick. 60 s of play gives about
  1,940 common ticks after kickoff (new-tp1: kickoff at index 194, last index 2134).
  That covers the faceoff and open play, but usually not a stoppage and the next
  faceoff. For a check across stoppages, pass `-Seconds 180`.
- **Versus repeat.** `[versus-repeat] start gate open` and the 1,800-packet
  summary appear in both copies' logs within 60 s (new-vs2: repeated ours 33,
  theirs 34). The E3 hold measurements (`NHL_DEDICATED_LAG` holds every 30 s)
  need more holds than 60 s gives, so pass `-Seconds 120` or more for them.

## Still slow, and why it was left

- **The title ignores START for about 45 s after launch** (new-tp1: the title is
  drawn 17 s after launch, and START is taken at about 45 s). Both copies take it
  at the same moment, so it looks like the game's own load and not the input.
  After START, about 17 s of loading (`db\nhlng.db`, content) passes before
  sign-in starts. This is in the game's start-up (the launch-speed work), not in
  this script.
- **"Connecting to the RinkSide servers" takes 20.1 s on every run, in both
  modes.** The clock starts at the Live service-ticket request (XLIVEBASE message
  0x5000F, which the SDK fails at once), and the Blaze redirector connect comes
  20.08 s later. Facts found:
  - **It is not the ticket.** A test build answered the ticket request at once
    with success (run tick-tp1, `NHL_DEV_FAST_TICKET`, not kept). The connect
    still came 20.09 s later.
  - **The wait is a poll, not a blocked thread.** Through the 20 s, DirtySock's
    NetConn idle (`sub_825783C0`) runs about 480 times a second
    (`XNetGetTitleXnAddr` from 825783DC). It makes no other traced call
    (`NHL_ONLINE_TRACE=2`).
  - **The NetConn state is not what it waits on.** The XNADDR flags the hook
    returns already map to the connected state (`sub_82577A40`). The 60 s
    timeout in NetConn is a different timer.

  **Found and fixed (b4de311).** The timer is an OSDK task, `sub_82E6DF78`, that
  sets the player's country before the Blaze login task runs. It reads the
  Live locale (`NetConnStatus('locu')`, `'zzZZ'` when unknown). While that is
  unknown and the Live user-info request is in flight (`'xnfo'` = `'~inp'`), it
  waits for it with a `now + 20000` deadline, re-checking only the locale.
  The user-info request is the 0x5000F the SDK fails, so the locale never
  arrives. Answering the ticket did not help, because the task never looks at
  the request again. The hook in `online/client/gm-connected/league_transport.cpp` ends the wait once
  `'xnfo'` stops saying `'~inp'`, and the country stays unknown, as after the
  timeout. Ticket request to redirector connect: 20.1 s to 0.1 s.
  - Found with temporary hooks:
    - a task-runner logger showed it was the only active task during the wait;
    - stacks at the connect and login points traced back through the Blaze job
      scheduler to it.
