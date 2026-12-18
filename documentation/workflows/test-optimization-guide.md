# Test optimization guide

Context for coding later: every way the RinkSide tests can be made faster, catch more, and reproduce
failures better, as a professional game studio's test team would set them up, each mapped to this repo
(files, symbols, switches). The rated to-do list is [rig-test-plan.md](rig-test-plan.md); this page is
the reasoning and the technical notes behind it. What exists today is described in
[testing-and-rigs.md](testing-and-rigs.md). Marks: "(inferred)" = not shown by code, "(unknown)" = not
established, "(experiment)" = needs a measurement before relying on it.

Goal (`AGENTS.md`): the rigs find bugs quickly and efficiently, unattended.

## 1. Where the time and the bugs go today

### Time (from `documentation/workflows/test-speed-online.md`, i7-8700K, `otp_match.ps1` Team Play, 60 s of play)

| Phase | Seconds | Share | Notes |
|---|---|---|---|
| Servers + copies start, boot to signed in | ~81 | 35% | title ignores START ~45 s after launch; ~17 s load after START; "Connecting to the RinkSide servers" waits 20.1 s on every sign-in (cause in that doc) |
| Menus: room, session, join, lobby | ~70 | 30% | state-gated on `NHL_APT_TRACE` already |
| Load + intro to puck drop | ~13 | 6% | |
| Play | 60 | 26% | the only part that tests the match |
| Stop + copy artifacts | ~6 | 3% | |
| **Total** | **~230** | | one scenario per boot |

Consequence: about three quarters of a match rig is set-up. The biggest speed wins are not booting for
every scenario and cutting boot and menu time, not shortening play.

### Bugs (git history, 2026-11)

- Player crash reports drive the fixes (PRs #214, #218, #220 in one week). Places: Versus team select,
  GM free agents, GM Connected draft, offline 32-team league, lobby component lookup. Most are in the
  front end and offline modes, which the online match rigs never visit.
- Desyncs between copies (opening faceoff archive, starting goalie byte) were found online by players,
  then pinned with digests.
- Rigs detect a crash only where they were written to: `null_guards_e2e.ps1` (crash file),
  `three_humans.ps1` (`[FATAL]`, process gone). Elsewhere a crash looks like a timeout.

## 2. Principles (what studios agree on)

1. **Tiers by cost.** Seconds: isolated drivers and server tests (CI already). Minutes: a smoke tier on
   every build (boot, menu, one seeded match). Tens of minutes: a PR tier. Hours: a nightly tier
   (everything, matrices, soak, monkey). Every tier is unattended and has a time budget.
2. **Build once, test many.** One build is archived with its hash; every tier and every machine tests
   that exact artifact. Results name the build hash.
3. **Deterministic by default.** Seeds pinned, clocks from the sim, presses on sim ticks. A
   nondeterministic test is a bug in the test or in the game, never "flaky, rerun".
4. **Fail fast, fail loud, fail with evidence.** Detect a crash, hang or desync the moment it happens;
   stop; collect a bundle (logs, crash file, screenshots, digests, pad script, env, seed, build hash).
5. **Every failure is reproducible.** A failure without a replayable recipe (seed + inputs + build) is
   triaged as "needs repro", and the tooling exists to produce one.
6. **Data-driven scenarios.** New coverage is a data file (route, scenario row, replay), not a new script.
7. **Machine-readable results.** One result schema; dashboards and history come from it.
8. **Track flakiness, do not hide it.** Rerun a failure to classify it (hard / intermittent), record the
   rate, fix the cause. Never skip or disable a check to get green.
9. **Test hooks must not change what they test.** Anything that runs in the simulation follows the
   lockstep rules (`re/hooking-guide.md`): read-only observers, no extra RNG draws, no wall-clock reads.

## 3. Make each run faster

| Technique | How in RinkSide | Status / notes |
|---|---|---|
| Wait on state, never sleep | `LogMatch` + `Until`/`Go` (`scripts/e2e/logscan.ps1`, `otp_match.ps1`) | done in Team Play; `-Versus`, `-ClassicMenu`, `music_check.ps1`, `menu_kbm_test.ps1`, `bench_playnow.ps1` still have many `Start-Sleep` (11-16 each). Replace each with a log line or an `[apt]` trace; add a log line in the game where a screen has none |
| Fast boot | `NHL_FAST_BOOT=4` (`shared/app/fast_boot.cpp`, guest time scalar until `nhlmainmenubackground.big`) | ~24.5 s -> ~10.4 s to the first menu; rigs use it, off by default for players |
| Profile templates | a script makes a profile past the first-run screens, language set, one Play Now played; rigs copy it into `out\online-local\p<N>\user` | today each rig relies on whatever profile is there; a never-run profile walks the first-run prompts |
| Warm caches | shared pipeline/shader cache per build (`bench_playnow.ps1` uses `out\bench\cache-warm`) | do the same for every rig; invalidate by build hash |
| Light copies | `NHL_TEST_LIGHT=1`: 640x360, SS 1, no shadow filter/blur, below-normal priority | already; consider a lower window for copies whose picture nobody checks |
| Shorter matches | Blaze `NHL_TEST_PERIOD_LENGTH` (`otp_match.ps1 -PeriodMinutes 1`) | already for end-of-match checks |
| Sign-in wait | the 20.1 s "Connecting to the RinkSide servers" poll | cause not found (`documentation/workflows/test-speed-online.md`); fixing it saves 20 s per copy per boot, players included |
| Title START wait | ~45 s from launch before START is taken | game start-up; part covered by fast boot (inferred) |
| **Reuse booted copies (warm pool)** | keep servers and copies up; after a scenario go back to the main menu instead of restarting; run the next scenario from there | biggest saving (~80-150 s per scenario). Needs a reliable "back to main menu" route and a check that the state is clean (log line, screen trace). `three_humans.ps1 -MatchCount` is the start of this (not usable yet: START opens no pause menu) |
| Reuse servers | start match server + Blaze once per suite, fresh accounts per scenario | `online_test.ps1 -Keep` keeps the db; add per-scenario account names instead of a wipe |
| Faster than real time sim (experiment) | offline seeded match with `NHL_DET_TICKCLOCK=1` and the guest time scalar > 1 during play | (unknown) whether the 60 Hz main loop and the sim follow the scalar; a 4x match would make long-run checks (stoppages, periods, penalties) cheap |
| Skip presentations | intro, replays, intermissions skipped by the rig (A taps) or by a test switch | presentation clock work in `presentation_clock_e2e.ps1`; a skip switch must not change the sim online |
| Parallel runs | several machines (each its own lock), or one machine running independent offline rigs at once | one PC is limited: a covered window stalls presents, focus and fixed ports are shared. Ports per slot already differ (`Slots.cs`); per-run port offsets would allow two online rigs on one PC (inferred) |
| Headless/offscreen rendering (experiment) | render to an offscreen target, no window | (unknown) in the Vulkan backend; would remove focus/covered-window limits and allow many copies per GPU |

## 4. Catch more per run

| Technique | How in RinkSide | Notes |
|---|---|---|
| Crash watchdog | each poll: process exited, new `logs/crash_*.txt` (`shared/diagnostics/crash_report.cpp` writes it next to the exe), `[FATAL]` line | fail naming the guest function from the crash file (`sub_X+off`) |
| Hang watchdog | log stops growing, `[nhl-vk-fps]` stops, or draws/frame stuck for N s | per-screen thresholds; screenshot + `NHL_THREAD_PROBE`-style dump of where guest threads wait (`shared/diagnostics/thread_probe.cpp`) |
| Desync watchdog | `[sync-check] ... differed`, `... the game rewinds`, `[sync-vote] ... differ`, relay `DESYNC` | already parsed by `tools/analysis/rig_report.py`; make them FAIL checks in every rig |
| Digests always on in match rigs | `NHL_PROBE=1` + `tools/analysis/digest_compare.py` pairwise | cheap; first differing tick and columns in the bundle |
| In-game invariant checks (soft asserts) | a host-side checker that reads game state at safe points and logs `[assert] <name>: <detail>`: puck inside the rink bounds, 0-6 skaters per side on the ice, goalie slot valid, scores never decrease, clock monotonic in play, guest pointers in mapped ranges at known hooks | read-only, sim-neutral (section 2 rule 9); the rigs fail on any `[assert]` line. Places to hook: the A tick callback that `sim_sync_jobs.cpp` / probes already use |
| Log lint | count `[error]`/`warning` lines per subsystem against a per-scenario budget; new kinds fail | catches regressions that do not crash |
| Performance budgets | fps and hitch thresholds from `tools/analysis/bench_fps.py`, sim CPU per tick from `tools/analysis/bench_pair.py`; fail past a budget, track trends | run on a quiet machine only; compare to the previous nightly |
| Memory and handle leaks | sample working set, handle count, guest heap use every 10 s; fail on growth over a soak | needs a soak tier (section 5) |
| Network trouble | `NHL_DEDICATED_LAG` profiles (`LagSim.cs`), `NHL_DEDICATED_DUPLICATE=1`, `NHL_TEST_CORE_HOST` delaying proxy | a nightly matrix in `otp_match.ps1` |
| Screenshot comparison | masked perceptual diff of the shots rigs already take against baselines (`tools/shot_compare.py`, to write) | for menu labels, badges, button icons now checked by eye |
| Server-side checks | Blaze and match server logs scanned for exceptions in every rig, not only the game's | `blaze.err.log`, `matchserver.log` |

## 5. Cover more

| Technique | How in RinkSide | Notes |
|---|---|---|
| Scenario matrix | one manifest row per scenario: mode (Team Play, Versus, EASHL, HUT, Play a Friend, offline), format (3v3, 5v5), topology (PeerHosted, Relayed, Dedicated), players (2-4), tunnel on/off, lag profile | run pairwise (each pair of values at least once) nightly instead of every combination |
| Route files | data files of pad presses + expected `[apt]`/log lines, run by one generic runner (`scripts/e2e/player_type_route.txt` is the first) | one route per fixed crash group, per menu area |
| Menu monkey | seeded random presses (`fuzz <seed> <n>` pad command or a driver), screen known from `NHL_APT_TRACE`, a blocklist (Exit Game, delete profile, overwrite save, settings that leave the rig stuck) | biased toward screens seen least; logs seed + last presses; finds the front-end crashes players report |
| Offline modes | Season, GM, GM Connected league (`-GmcTemplate`), 32-team league, Be A Pro, Hockey Shop, roster saves | most player crash reports come from here; profile templates per mode state (mid-season, league with draft due) |
| Soak tests | many matches back to back in one boot; menus for hours | leaks, slow degradation, state that survives between matches (warm pool needs this anyway) |
| Hook coverage | count calls per hooked guest function during a run (a counter beside each `REX_FUNC` hook, dumped at exit), report hooks never hit by any rig | 576 named functions (`re/function-index.md`); untested hooks are where the next bug hides |
| Real player data | replays of prod matches (section 6), crash groups from `/api/reports` | tests what players actually do |

## 6. Reproduce exact moments

| Technique | How in RinkSide | Notes |
|---|---|---|
| Seeded offline match | `NHL_DEV_BENCHSEED`, `NHL_DET_TICKCLOCK=1`, `NHL_DET_RNGSEED`, `NHL_DET_CAMGATE=1`; pad `tick <n> <button>` | exists (`bench_playnow.ps1`) |
| Pad recorder | `NHL_DEV_PAD_RECORD=<file>` in `shared/diagnostics/dev_pad.cpp`: write the real pad's state changes as dev-pad commands, ms in menus, `tick <n>` lines in a match (`BenchATicks()`) | a tester's manual session becomes a replayable script |
| Tick-log replay of online matches | relay tick log (`NHL_DEDICATED_TICKLOG`, `Telemetry/TickLog.cs`: per-tick input payloads + lobby bytes) served by a stand-in relay to one copy in the observer role (`NHL_OBSERVER=1`, `online/client/spectating/observer_feed.cpp`) | first check that tick log payloads map 1:1 onto observer TICK frames (`ObserverStream.cs`) |
| Seek to a faceoff | store faceoff checkpoint (C1) bytes in the tick log (today only `snap` with a size); the replay loads the last one before the moment (`online/client/spectating/observer_join.cpp`) | the game's own restore is the practical save state; full emulator save states are not worth it in a static recompilation |
| Replay validity | compare replay digests with the recorded sync records; an early mismatch = invalid replay, and a lead on a determinism hole (`documentation/archive/netcode-research/a5-wallclock-readers.md`) | |
| Version pinning | build hash (and game files / roster hash) in the tick log `setup` line, the pad recording header and `result.json` | a replay runs only on its build |
| Repro bundle | on any failure, one folder/zip: logs of every copy and server, crash files, shots, digests, pad scripts, env, seed, build hash, command line to rerun | the rig's `-Out` folder, made complete and uniform |

## 7. Triage faster

| Technique | How in RinkSide | Notes |
|---|---|---|
| Crash grouping | match server groups `/api/reports` by top guest frame + build | shows which bug is new, which came back |
| Automatic bisect | keep the last N builds; run a failing replay/route on each, report the first bad build (and, with digests, the first differing tick) | needs build archive + replays |
| Flake classification | rerun a failure up to 2 times; hard (3/3), intermittent (1-2/3); record the rate per check | never skip a check; an intermittent desync is a real bug |
| Result history | every `result.json` kept; trend of step times, fps, sim CPU, flake rate per check | step times rising = a slowdown before it is noticed |
| One report | `tools/analysis/rig_report.py` grows into JUnit XML (GitHub annotations) + an HTML page with shots and the bundle links | |
| Ownership | each check names its doc page and source file in `result.json` | the failure says where to look |

## 8. Infrastructure

- **Runner:** a self-hosted Windows machine with a GPU and the game files, label `nhl-rig` (the release machine
  `nhl-release`, `tools/deploy/setup_runner.ps1`, or a second PC). Must keep a display on, never sleep, no
  screen saver, the game windows uncovered (a covered window stalls presents).
- **Machine health check before a suite:** GPU driver version, free disk, no leftover `nhllegacy` or server
  processes, no stale lock, ports free, game files hash. Fail the suite as "machine", not "game".
- **Lock as a service:** the file lock (`D:\rinkside-wt\game-run.lock`) becomes a path from
  `RINKSIDE_RIG_LOCK`, taken by every rig with game windows, with the owner and start time written into it
  so a stale lock is detected and removed automatically.
- **Triggers:** smoke on every build of `master`/`staging`; PR tier on demand (label or comment) and before
  merge for game changes; nightly everything; release gate = PR tier + replay suite on the release build.
- **Budgets:** every scenario has a time budget (`-Budget` today); the suite has one too, and reports which
  scenarios went over.

## 9. Rig authoring standards (for new and migrated rigs)

1. Use the shared module (`scripts/e2e/rig/Rig.psm1`, to write): lock, `Say`/`Verdict`, `Send`, `Until`/`Go`,
   watchdogs, cleanup.
2. No `Start-Sleep` for a screen; wait on a log line or `[apt]` trace; add a game log line if none exists.
3. Every wait time-boxed; a timeout takes a screenshot of every copy.
4. Every check is a `Verdict` with a stable name (used for history and flake rates).
5. Write `summary.txt` and `result.json`; exit code 0 = pass, 1 = test failure, 2 = machine/setup failure.
6. Pinned seeds and deterministic switches unless the test is about the non-deterministic path.
7. Scenario data in files (routes, manifest rows), not in the script.
8. Start from a profile template and a warm cache; never depend on the state a previous run left.
9. Document the rig in `testing-and-rigs.md` and the manifest in the same change.

## 10. Anti-patterns to remove

- Fixed sleeps sized for one PC ("sized for the optimized build on an i7-8700K").
- Retrying a whole run until it passes.
- Helpers copied between scripts.
- Hardcoded paths (`D:\...`, `E:\Repositories\...`, `H:\Emulators\...` in old scripts, a fixed `csc.exe` path).
- Checks that only print (`Say`) where a verdict is meant (observer digest comparisons in `otp_match.ps1`).
- A crash reported as "no X after N s".
- Test switches that change the simulation online without saying so.

## 11. Open questions

- Can the guest time scalar speed up a match offline while keeping it deterministic? (unknown)
- Can the Vulkan backend render offscreen so copies need no visible window? (unknown)
- Why does sign-in wait 20.1 s? (unknown; `documentation/workflows/test-speed-online.md`)
- Do tick log payloads map 1:1 onto observer TICK frames? (unknown; plan item 5.2)
- What blocks START opening the pause menu in `three_humans.ps1` matches (`-MatchCount`)? (unknown)
