# Spectating: combined test plan

One ordered plan for everything merged on `integrate/spectating`: the Blaze and relay side (exp/observer-server), the node (exp/spectate-node), the game's observer core (exp/observer-game), the native front end (exp/spectate-ui), Versus/HUT and full-lobby observers (exp/observer-versus), and the match server, website and rink feed (exp/spectate-web). Nothing in it has been run yet.

Design: [observer-spec.md](netcode-research/observer-spec.md) (sections 4-7, 11, 12), [spectating.md](spectating.md), [spectate-ui.md](spectate-ui.md).

Each step gives the command, what to look for, and the hypotheses it settles (H-numbers, listed once at the end). Do the steps in order: a later step assumes the earlier ones passed. Stop at the first failure and fix it before going on.

## 0. Setup (once)

- Build everything:
  - the game: `scripts\_game_ffx_build.bat`, giving `out\build\win-amd64-vk-ffx\nhllegacy.exe`;
  - the servers: `dotnet build` of `tools\blazeserver\BlazeServer.csproj` and of `tools\zamboni\{ZamboniDedicated,ZamboniGameServerProvider,ZamboniSynth,ZamboniUltimateTeam}`;
  - the node: `cargo build` in `tools\rinkside-rs`.
- In every rig command below, pass `-Exe out\build\win-amd64-vk-ffx\nhllegacy.exe` (the rig's default is the optimized build), and `-GameRoot <game files>` when no `game\` junction sits beside the exe.
- Game runs hold `D:\rinkside-wt\game-run.lock`; the rig takes it itself.
- `<r>` is a fresh results folder per run.

## 1. Unit tests (no game, no network)

| # | Command (repo root unless noted) | Look for | Settles |
|---|---|---|---|
| 1.1 | `cmd /c "call scripts\_env.bat && clang++ -std=c++20 -I. tools/test_observer_feed.cpp -o %TEMP%\tof.exe && %TEMP%\tof.exe"` (`_env.bat` puts clang on the path) | exit 0: TICK/LIVE/LOBBY parsers on the spec vectors, SlotRules, SyncCheck, SpectateSession, FastForward | parsers and rules match C3/C3b (no hypothesis) |
| 1.2 | `cmd /c "call scripts\_env.bat && clang++ -std=c++20 -I. tools/test_observer_pair.cpp -o %TEMP%\top.exe && %TEMP%\top.exe"` | exit 0: PairRules waits on Empty without repeat, gates both slots and repeats with it, ranks slots | the Versus rules equal versus_repeat.cpp's (the slot-rank part stays H13) |
| 1.3 | `cd tools; python -m unittest test_spectate_texts` | OK | the loc keys are added to every `nhl_*.db` |
| 1.4 | `cd tools\matchserver; python -m unittest test_spectate test_matchserver` | OK | C10 queue, ack and status, long-poll hold and cap, rink batch checks, C6 SSE, lobbies' `watchable`/`watchers` |
| 1.5 | `cd tools\rinkside-rs; cargo test -p rinkside-node` | all pass, including `tests/link.rs` (observer_hello up the link, revoke down to the relay's stdin) | the node side of C11 and the hello frame |
| 1.6 | `powershell -File tools\test_observers.ps1` (Blaze built Debug first) | exit 0 | C1 refusals (403 private, 403 full lobby without the alias, 409, 429), token vector, roster order, Watchers() (spec 4.5) |
| 1.7 | `powershell -File tools\test_observer_relay.ps1` | exit 0 | token and TICK vectors, LIVE, LOBBY framing, the managed `revoke` command (C11), observers kept out of rosters, CombinedInputs and the start (spec 5.4) |

## 2. Server checks (no game copies)

| # | Command | Look for | Settles |
|---|---|---|---|
| 2.1 | `powershell -File scripts\online_test.ps1 -Otp` with `$env:NHL_DEDICATED_OBSERVER_KEY = "k1"`; then `Invoke-RestMethod http://127.0.0.1:8082/nhl14/observers -Method Post -Headers @{"X-Observer-Key"="k1"} -ContentType application/json -Body '{"player":"Player1"}'` before any game | 404 (no relay-hosted game); a wrong key answers 403; a body without `player` 400 | C1 errors on a live server |
| 2.2 | Same Blaze: `Invoke-RestMethod http://127.0.0.1:8082/nhl14/spectatable -Headers @{"X-Observer-Key"="k1"}` and `.../observers` | `{}` for both with no game | C2 and C2b answer when idle |
| 2.3 | Match server with `$env:RINKSIDE_BLAZE_API = "http://127.0.0.1:8082/nhl14"` and `$env:RINKSIDE_OBSERVER_KEY = "k1"` set before 2.1 (the rig's match server inherits them); `Invoke-RestMethod http://127.0.0.1:8470/api/lobbies` | no errors in `out\online-test\matchserver.log`; no spectatable poll while Blaze lists no game | the "only while a game is listed" poll of spectating.md |
| 2.4 | `scripts\online_test.ps1 -Stop` | every process gone | clean stop |

## 3. Two copies plus an observer (the rig)

Every run: `powershell -ExecutionPolicy Bypass -File scripts\otp_match.ps1 -Out <r>\<name> -Exe out\build\win-amd64-vk-ffx\nhllegacy.exe ...`. The pass rules are observer-spec.md section 7 ("Pass (all must hold)"): copy 3's digest equals p1's and p2's on every common row from kickoff (`digest_p*_p*.txt` in `-Out`), the players' timing stays within section 7's limits of a base run, and the relay log shows the observer in no CombinedInputs, roster mask or vote.

| # | Command (`-Env` adds to all three copies) | Look for | Settles |
|---|---|---|---|
| 3.1 | base: `-Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"` | p1 = p2 from kickoff | the baseline for 3.2-3.5 |
| 3.2 | from the start: `-Observer -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"` | rig says `observer @Observer1 minted ... 0 s behind`; p3 log: `[observer] N players: local index N+1`, `ConnApi -> game index`, `setup state 5`, SITCOM lines, no `sync mismatch`; `shots\p3_*` show the walk reaching the match; `[observer] requested camera`; at the end `leaving`/post-game. Digest pass rules 1-5 | H1-H9, H11, H12, H14, H24, H28, H29 |
| 3.3 | mid-match: `-ObserverJoinAt 60 -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"` | p3: `guest clock x8` then `x1`; `stream lobby message: tick ...` lines; digest pass from kickoff; it reaches live within about 60 s of play | H10, H15, H16, H17 |
| 3.4 | Versus: `-Versus -Observer -Env "NHL_PROBE=1,NHL_VERSUS_REPEAT=1"`. If the rig's mint fails with 403, the 2-slot lobby has no free last slot: rerun with `$env:RINKSIDE_OBSERVER_ALIAS = "1"` set first | p3: `OSDK mode 1: 2-player comm, Empty repeats`, `Versus relay slot -> game index: ...->0 ...->1 (by rank)`; no warning that the named mode differs; digest pass | H13, H18, H19 |
| 3.5 | Versus without repeat: `-Versus -Observer -Env "NHL_PROBE=1"` (alias as in 3.4) | p3: `Empty waits`; digest pass (the players' copies freeze on a late input as stock does) | H13 for the stock 2-player rule |
| 3.6 | Repeat 3.4 twice more | the same p3 result each time | the Versus result is not a one-off |
| 3.7 | Full lobby with the alias: 12 players in one relay Team Play game and one observer, Blaze with `ObserverAliasSlot` (`$env:RINKSIDE_OBSERVER_ALIAS = "1"`). The rig drives at most 4 copies (`online_test.ps1 -Count`), so this needs 12 copies on several PCs (`NHL_ONLINE_IP` per copy) pointed at one Blaze, and a mint for one player's game as in otp_match.ps1's StartObserver | observer log: `12 players: local index 12` and `full lobby: index 12 aliases player 12's`; player 12's skater is never driven by the observer's pad; no `sync mismatch`; Blaze roster shows the observer at slot 12 | H20, H21 |

## 4. In-game spectating from the lobby (C8, no NHL_OBSERVER)

Start: `$env:NHL_DEDICATED_OBSERVER_KEY = "k1"; powershell -File scripts\online_test.ps1 -Otp -Count 3 -Exe out\build\win-amd64-vk-ffx\nhllegacy.exe`. Players 1 and 2 start a relay Team Play match (by hand, or with the pads as otp_match.ps1 does). Player 3 is driven by hand.

| # | Action | Look for | Settles |
|---|---|---|---|
| 4.1 | P3: Community > Lobby > Team Play Lobby > Y View Sessions | the match listed (In Progress, from 6.x the native row) and selectable; Blaze log lists it in criteria and room lists with RSLIVE | H22, H23 |
| 4.2 | P3 picks it | Blaze: spectate join, `@Player3` roster entry; P3 log: `[observer] spectating game ... stream ...`, then the same lines as 3.2 (catch-up if late); P1/P2 logs: nothing about `@Player3`; `RSWCH` = 1 on all copies | H24, H25, H26 |
| 4.3 | P3 watches 2 minutes | no `sync mismatch`; P1/P2 timing unchanged (probe lines) | H6, H7 |
| 4.4 | P3 stops spectating (spectator menu > Stop Spectating > Yes, or leave the game) | P3 log: `[observer] leave requested`, `leaving: every player dropped locally`, then `off: left the game`; P3 back in the menus; Blaze: RemovePlayer, relay `NO expired` on the old token; RSWCH back to 0 | H27 |
| 4.5 | P1/P2 start a second match; P3 spectates it from the list | the role starts again (`spectating game ...`) and plays; no alias or Versus state from the first game | the per-game reset (ResetRole) |
| 4.5b | P3 rejoins the match it left in 4.4 | KNOWN BUG, expected to fail: `SpectateSession` keeps the left game in `done_` after the pump shows no game, so the same game id never starts the role again and P3 sits in a spectator slot as a player. Fix: clear `done_` when `Update` sees game 0 | records the bug |
| 4.6 | P3 plays a normal match afterwards | no `[observer]` lines except probe ones; P3 sends inputs normally | the role is fully off between games |
| 4.7 | Repeat 4.1-4.4 with P1/P2 in a relay Versus match (rig started with `-VersusRelay` and `NHL_VERSUS_REPEAT=1` on every copy) | P3: `OSDK mode 1 ...`, mode named by RSMODE agrees | H13, H18 on the C8 path |

## 5. Website Watch (C10)

Same rig as section 4, with `$env:RINKSIDE_BLAZE_API = "http://127.0.0.1:8082/nhl14"` and `$env:RINKSIDE_OBSERVER_KEY = "k1"` set before `online_test.ps1`. Open `http://127.0.0.1:8470` and sign in as Player3 (password `online-test`).

| # | Action | Look for | Settles |
|---|---|---|---|
| 5.1 | P3 in the menus, online; press Watch on the live game | page: "Your game is joining…", then "Joined"; P3 log: `[spectate-remote] watch game ... : joined`, `[observer] remote spectate: game ... joined to spectate`, then as 4.2; Blaze: the join found by id, by inviter, by XNKID or byte-swapped id (log says which) | H30, H31, H32 |
| 5.2 | P3 in a match as a player; press Watch | page: "You're in a match: finish it first."; P3 stays in its match | Busy path |
| 5.3 | P3 offline (online off in the game); press Watch | "Couldn't join: go online in your game..." | NotOnline path |
| 5.4 | P3 closed; press Watch, start P3 within a minute | "Open RinkSide to watch..." then the join | the 60 s hold |
| 5.5 | Watch on a finished game id (`POST /api/spectate` by hand) | P3 log: `no game joined in 60 s` or the game joined without RSOBS; page: "Couldn't join." | the failure path |
| 5.6 | Idle P3 for 5 minutes | match server log: about 2 pending requests a minute from P3 | the long-poll cost |

## 6. Native UI screenshots (spectate-ui.md "Order of runs")

Same rig as section 4. Screenshot each item.

| # | Action | Look for | Settles |
|---|---|---|---|
| 6.1 | Launch once | six `[spectate-ui] ... patched` lines; then `python tools/check_spectate_assets.py <root>` on the folder those movies were written to (`cache` in `PrepareSpectateAssets`, src/branding_assets.cpp) exits 0 | H33 |
| 6.2 | Online, no spectators: pause menu; game browser with no live game | no "Watching" line; stock rows | nothing shows when off |
| 6.3 | With `NHL_LOG_ASSET_OPENS=1` on P3: game browser with a live game | row "In Progress", legend "A Spectate"; one `rsstate.big` open a second | H34, H35, H36, H37 |
| 6.4 | A on it | scorebug tag "SPECTATING  Catching up..." then "SPECTATING  LIVE", controls line | H38, H39 |
| 6.5 | START on the spectator | Resume / Camera / Stop Spectating; Camera > Follow Puck, Follow Player, Next Player, each with a camera shot | H40, H41 |
| 6.6 | A player opens the pause menu | "1 Watching" | H23 (RSWCH on players), H40 |
| 6.7 | Spectator: Stop Spectating > Yes | back to the menus, every screen shot | H27, H42 |
| 6.8 | From the menus, website Watch | "Joining match to spectate..." popup, then 6.4's screens; with a finished game id, the failure popup | H43 |
| 6.9 | Spectator whose scorebug loaded before the role came on (join from 6.3 after P3 played an online match in the same session) | the tag still appears | H44 |

## 7. Rink feed (C6)

| # | Command | Look for | Settles |
|---|---|---|---|
| 7.1 | Match server with `$env:RINKSIDE_RINK_KEY = "r1"` too; P1/P2 in a relay match; `powershell -File scripts\rink_observer.ps1 -Game <exe> -MatchServer http://127.0.0.1:8470 -BlazeApi http://127.0.0.1:8082/nhl14 -BlazeHost 127.0.0.1 -BindIps 127.0.0.5 -Hours 0.5` | the script mints and starts one copy; `/api/lobbies` shows `"rink": true`; `curl.exe -N http://127.0.0.1:8470/api/rink/<gameId>/stream` gives one event a second | the C6 post and SSE path |
| 7.2 | Website: Live rink on that game | dots inside the 61 x 26 m rink, moving with play; score, period and clock match the game | H45, H46, H47 |
| 7.3 | End the match | `end` event 90 s after the last batch; the script stops the copy 2 minutes after the game leaves the list | the cleanup rules |

## 8. Node path

Blaze with `ZamboniTopology: NodeLink`, `NodeLinkPort` and `NodeKeysFile`, and one `rinkside-node --config <node.json>` with `link.connect`, `link.node_id` and `link.key_file` (docs/orchestrator-design.md, sections on the node config and Blaze's NodeLink). The node's environment carries `NHL_DEDICATED_OBSERVER_KEY` equal to Blaze's ObserverKey.

| # | Action | Look for | Settles |
|---|---|---|---|
| 8.1 | Two copies start a Team Play match placed on the node | the relay was started with `--game-id <id>` | node side of C1/C3 |
| 8.2 | Mint an observer and start an observer copy (otp_match.ps1's StartObserver env by hand, or a C8 join) | relay stdout `observer_hello`; Blaze receives it over the link and admits the '@' sign-in; the observer plays as in 3.2 | the hello gap closed over the node |
| 8.3 | The observer leaves | Blaze sends `revoke` on the link; relay stdout `{"ev":"revoked",...}`; the old token answers `NO expired` | C11 end to end |
| 8.4 | Remote ZProtocol provider (no node link) | '@' sign-ins refused (fail closed) | spec 11.1 "Gaps left" |

## 9. CPU on a 2-core budget

Server processes (Blaze with its relays, the match server, and a node's relays) pinned to two cores: after start, `foreach ($p in Get-Process blazeserver,ZamboniDedicated,python -ErrorAction SilentlyContinue) { $p.ProcessorAffinity = 3 }`. Game copies stay unpinned. Sample with `typeperf "\Process(*)\% Processor Time" -si 1 -sc 120 -o <r>\cpu.csv`.

| # | Load | Look for | Settles |
|---|---|---|---|
| 9.1 | 2 players, no observer, 2 minutes of play | baseline server CPU and the players' probe timing | baseline |
| 9.2 | 2 players and 1 observer (3.2's setup) | server CPU within a few points of 9.1; players' timing within section 7's limits | fan-out cost (spec 11.1) |
| 9.3 | 2 players, 1 observer joining at 120 s (3.3) | no spike that delays the players' ticks during the joiner's catch-up (256 KB per turn cap) | the catch-up cap |
| 9.4 | Match server: 3 open games idle 5 minutes, 1 website tab hidden, 20 SSE viewers (`curl.exe -N` x20) on a rink game | match server near idle between batches; hidden tab sends nothing | spectating.md "Load on a small server" |
| 9.5 | Website Watch storm: 10 presses in 5 minutes on one account, then an 11th | the 11th refused (`SPECTATES_PER_ACCOUNT`) | the rate limit |

## 10. Server performance (exp/server-perf)

Four behaviour-preserving changes on the servers: the relay's per-tick and per-packet allocations, Blaze lookup indexes, coalesced game-list passes, and a presence club cache. Run 10.1-10.2 with the unit tests in section 1, and 10.3-10.5 before section 3: the observer runs assume the players' path is unchanged.

| # | Command | Look for | Settles |
|---|---|---|---|
| 10.1 | `powershell -File tools\test_server_perf.ps1` | prints `all passed` | the relay's pooled tick and packet paths and the tick log writer |
| 10.2 | `powershell -File tools\test_observers.ps1`; `powershell -File tools\test_observer_relay.ps1` | both exit 0 on the merged servers | the perf changes keep the observer paths |
| 10.3 | `$env:NHL_DEDICATED_TICKLOG = "<r>\ticklog-<branch>"`; `otp_match.ps1 -Out <r>\perf-base-<branch> -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"`, once on master and once on integrate/spectating | p1/p2 digests equal from kickoff in both runs; relay catch-up ticks and per-slot starved ticks within section 7's limits of master; "Play started (N ms...)" within ±5 s; the tick-log lines have the same shape (keys and order) on both | the relay changes preserve timing and the tick log |
| 10.4 | As 10.3 with `-Versus` and `-Env "NHL_PROBE=1,NHL_VERSUS_REPEAT=1"` | the same comparisons | the same for Versus on the relay |
| 10.5 | Manual Blaze checks, each compared with master on the website's `/api/online` and `/api/lobbies`: sign in, then again from a restarted game; join, leave and rejoin; matchmake twice in a row; sign out while in a lobby; the rig's lobby walk screenshots (`p_05_room`, `p_06_sides`); EASHL club and practice rooms still list their club's game; the browser head count updates within about 1 s; an EASHL club game card shows both clubs correctly, and its grouping updates with the next push after a player leaves | the same answers as master, apart from the differences below | the lookup indexes, the coalesced lists and the club cache |

Known behaviour differences (not failures):
- Game lists update up to 100 ms later, with one notification per burst.
- Club grouping on the website can lag up to 60 s.
- Blaze's indexes return the latest match where the old scan returned an arbitrary one. This only happens in states the code already treats as broken: two sessions on one connection id, duplicate names, or a player in two games.

## Open hypotheses

Each is listed once; the step that settles it is in brackets.

1. The observer's room list position and the rig's mint after P2 joins do not confuse P2's blind walk (spec 8.7). [3.2]
2. OTP's capacity is at least 3, so slot capacity−1 is free in a 2-player lobby (spec 10). [3.2]
3. Team Play setup's 'osdk' messages reach the observer through the relay's forwarding alone; MSG_ADVANCE arrives this way or via NotifyGameStateChange (spec 10). [3.2]
4. Relay slot = ConnApi index = game index on the observer as on players (spec 6.3, 10; d1b C11). [3.2]
5. The Magnum receive's r5 is the sender's game index (spec 6.5). [3.2]
6. The self-check's decoded tail is read before an unpack that does not write it (observer_feed.cpp). [3.2, 4.3]
7. The presentation-ready latch keeps the observer from reaching SYNCHING late (spec 8.1). [3.2, 4.3]
8. The menu walk's screen anchors are the files those screens open (observer_walk.cpp). [3.2]
9. The post-game menu's first entry leaves to the lobby (observer_walk.cpp). [3.2]
10. A mid-match joiner walks setup and loads as the players did, with the replayed removals and join/complete pairs (spec 11.1). [3.3]
11. The 2-player link-down skip loses nothing after StartMatch but lobby messages (observer.cpp, sub_83210FB8). [3.4]
12. The feeder runs on the net pump's thread, so StartStream, ResetRole and the feeder share state without locks (observer_feed.cpp, observer.cpp). [3.2, 4.5]
13. Versus: relay slot rank = game index, as the roster is built in mSlotId order (observer_modes.h, spec D3). [3.4, 3.5, 4.7]
14. Camera ids: 1 frames the play around the puck, 6 follows the player in state+0x490 (observer_camera.cpp). [3.2, 6.5]
15. C3b: the forwarded LobbyMessage payload is exactly sub_8320F290's r6/r7 buffer (observer.cpp). [3.3]
16. C3b: the NetGameLink fragment header is 12 bytes and later fragments carry one as long (spec C3b, ObserverStream.cs). [3.3]
17. Shared IP: a player's game connects within seconds of its reservation, an observer's only after its walk (spec 11.1, Dedicated.cs). [3.3]
18. HUT games are listed in the Versus Lobby (observer_walk.cpp). [3.4 with HUT]
19. A Versus lobby has no free last slot, so its observer needs `ObserverAliasSlot` (rig: `RINKSIDE_OBSERVER_ALIAS=1`). [3.4]
20. With index 12, the 29 own-flag test sites, the type-2 receiver, CreatedPlayer apply and the drop handler are every place the aliased index reaches (observer_alias.cpp). [3.7]
21. Blaze's mSlotId 12 keeps the observer's ConnApi entry out of the multi comm's 12-entry table (observer_alias.cpp). [3.7]
22. Private or invite-only means open to none of browsing, matchmaking or joining by player (C1, Observers.cs). [4.1]
23. Stock clients ignore attributes they do not know (RSWCH, RSLIVE, RSMODE; C9, ServerGame.cs). [4.1, 6.6]
24. The game is in the SDK GameManager registry from the pump that handles NotifyGameSetup, before setup state 0 (observer_session.cpp). [4.2]
25. The game client does not hide IN_GAME entries itself; the room UI lets a user pick one (spec 6.6, C8). [4.1, 4.2]
26. The joined game sends JoinGame for an IN_GAME game with no client-side refusal (spectate-ui.md 4). [4.2]
27. RequestLeave's stock flows (all players dropped in the match; failed setup before it) take the copy out of the Blaze game and back to the menus (observer_session.cpp). [4.4, 6.7]
28. Players' timing is unchanged by a rendering third copy on the same PC, or the base run with an idle third copy shows the same (spec 7). [3.2]
29. The observer never delays the players' start (spec 5.4, live). [3.2]
30. The website Watch join is GameManager JoinGame, and its mGameId is one half of the XNKID (C8, GameManager.cs). [5.1]
31. The invite flow accepts an XNKID without the online-peer bit and an empty XNADDR (spec 6.6). [5.1]
32. RequestSpectate may be called from the poller's worker thread, and Started means the join began (spectate_remote.cpp). [5.1]
33. The Apt loader runs an Action item appended after the root frame's InitActions; pointers in the block are file offsets (spectate-ui.md 3). [6.1, 6.3]
34. A new empty clip and loadMovie reopen `rsstate.big` every second: no cache by path (spectate-ui.md 1). [6.3]
35. `game/rinkside/rsstate.swf` maps to `fe\ion\game\rinkside\rsstate.big` (spectate-ui.md 2). [6.3]
36. A live entry's `GetAttribute("RSLIVE")` returns the list entry's attribute (spectate-ui.md 4). [6.3]
37. The first help item is A when `canJoinSession` is true (spectate-ui.md 4). [6.3]
38. overlay_0 or overlay_27 is the online scorebug; the HUD font renders in a created text field (spectate-ui.md 5). [6.4]
39. The scorebug's interval starts in online matches. [6.4]
40. START on the spectator opens `onlinepauselimited` or `offlinepause` locally; `isHidden` works for root items; a non-key item name shows as is (spectate-ui.md 6). [6.5, 6.6]
41. `MenuCallback("Resume")` closes the menu; `gStdPopup.showByObj` without a callback keeps it (spectate-ui.md 6). [6.5]
42. After `RequestLeave()` the stock end-of-match flow takes the copy back to the menus (spectate-ui.md 7). [6.7]
43. `zoneonlinemain` is loaded in the online menus; a 0-button popup shows as the wait popup and `deletePopup` closes it (spectate-ui.md 8). [6.8]
44. Movies loaded before the role switched on still read `rsSpec` when shown (spectate-ui.md 9). [6.9]
45. World units are metres with x along the rink's length (rink_feed.cpp). [7.2]
46. Players off the ice stand outside the boards (rink_feed.cpp). [7.2]
47. The batch's `t` (the copy's own sim tick) is good enough to order batches; the relay tick is not needed (rink_feed.cpp). [7.2]
