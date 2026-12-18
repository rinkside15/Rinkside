# Rig test plan

Goal: the E2E rigs in `scripts/` find bugs quickly and efficiently, unattended. This page is the plan to get
there: what to build, in order, rated. Importance (1-5): how much it helps find or fix bugs. Ease (1-5, 5 = easy):
estimates from reading the code, not measured. Mark items here as they land (status column below the table), and describe what was built in
[testing-and-rigs.md](testing-and-rigs.md). The reasoning and technical notes for every item are in
[test-optimization-guide.md](test-optimization-guide.md).

## Why (state on 2026-11-26)

- `Say`, `Verdict`, `Send`, `Until`, `Go` are copied into 14 rigs; fixes do not spread.
- Three result formats (`summary.txt` / `result.txt` / `results.txt`; `RESULT PASS` / `result: PASS` / `[language] PASS`): nothing can collect them.
- Only `null_guards_e2e.ps1` looks for `crash_*.txt`, only `three_humans.ps1` for `[FATAL]`: a crash elsewhere fails as a timeout or not at all.
- Players find the crashes (PRs #214, #218, #220 in one week: GM free agents, GM Connected draft, 32-team league, Versus team select), on menu paths no rig walks.
- No rig runs automatically; the self-hosted `nhl-release` Windows runner (`release.yml`) already has the game and a GPU.
- The lock defaults to `D:\rinkside-wt\game-run.lock` and 9 rigs that open game windows do not take it.

## Plan

| # | Item | Imp. | Ease | Notes |
|---|---|---|---|---|
| **Phase 1: shared rig base** |||||
| 1.1 | Write down the shared module's failure modes (stale lock, pad file locked, log replaced, copy dies before its first log line) | 3 | 5 | `AGENTS.md` rule |
| 1.2 | `scripts/e2e/rig/Rig.psm1`: `Say`, `Verdict`, `Send`, `Until`, `Go`, `LogFrom`, lock, `finally` cleanup; `otp_match.ps1` first | 5 | 4 | done when `otp_match.ps1` uses it and passes |
| 1.3 | Lock path from `RINKSIDE_RIG_LOCK`; every game-window rig takes it | 3 | 5 | |
| 1.4 | Every rig writes `result.json` (checks, timings, build hash, seed, artifacts) beside `summary.txt` | 4 | 5 | |
| 1.5 | Move the other 13 rigs onto the module | 3 | 3 | one per change, each run on the PC |
| 1.6 | Update `testing-and-rigs.md` sections 2 and 13 | 2 | 5 | |
| **Phase 2: watchdogs in every rig** |||||
| 2.1 | Each poll: process exited, new `logs/crash_*.txt`, `[FATAL]` line; fail naming the guest function | 5 | 5 | best return for the work |
| 2.2 | Hang: log stops growing or `[nhl-vk-fps]` quiet for N s; screenshot and fail | 4 | 4 | |
| 2.3 | `[sync-check] ... differed` / `DESYNC` lines become FAIL checks | 4 | 5 | |
| 2.4 | Proof: a deliberate crash (null guard off) fails any migrated rig with the crash file attached | 3 | 4 | |
| **Phase 3: suite runner and nightly** |||||
| 3.1 | `scripts/e2e/run_suite.ps1` with tiers in a manifest: smoke ~3 min, PR ~20 min, nightly 1-2 h | 4 | 4 | |
| 3.2 | `tools/analysis/suite_report.py` merges `result.json` into JUnit XML + HTML with screenshots | 3 | 4 | |
| 3.3 | `nhl-rig` runner label and a nightly workflow | 5 | 3 | machine setup: GPU, windows in front, lock shared with releases |
| 3.4 | Done when a nightly report appears on GitHub with nobody starting it | 4 | 4 | |
| **Phase 4: determinism** |||||
| 4.1 | One seed run twice on one build: identical digests | 5 | 5 | `bench_playnow.ps1` + `digest_compare.py` |
| 4.2 | Golden digest of the last good build, compared per build | 4 | 4 | needs a rule for updating it on purpose |
| 4.3 | Both in the smoke tier | 4 | 5 | |
| **Phase 5: reproducing exact moments** |||||
| 5.1 | Pad recorder `NHL_DEV_PAD_RECORD` (`shared/diagnostics/dev_pad.cpp`): ms in menus, `tick <n>` in a match | 5 | 4 | done when a recorded match replays to the same digest |
| 5.2 | Check that tick log input bytes map 1:1 onto observer stream TICK frames | 4 | 5 | decides 5.3 |
| 5.3 | `tools/ticklog_replay`: stand-in relay serving a tick log to an observer copy | 5 | 2 | biggest gain; ease unknown until 5.2 |
| 5.4 | Replay validity: replay digests vs the recorded sync records | 4 | 4 | |
| 5.5 | Build hash in the tick log `setup` line | 3 | 5 | |
| 5.6 | Faceoff checkpoint (C1) bytes in the tick log; start a replay at a chosen faceoff | 4 | 2 | |
| 5.7 | Keep tick logs of games with a crash report, desync report or sync-vote drop; reports carry the game id | 4 | 3 | |
| 5.8 | Bisect: same replay on two builds, first differing tick | 3 | 4 | |
| 5.9 | Replay files with expected outcomes in the nightly tier | 4 | 4 | |
| **Phase 6: finding new bugs** |||||
| 6.1 | Seeded menu monkey (`fuzz <seed> <n>`), blocklist of dangerous screens, seed and last presses logged on a crash | 5 | 3 | |
| 6.2 | Match server groups crash reports by top guest frame and build | 4 | 4 | |
| 6.3 | Generic route runner + one route file per fixed crash group | 4 | 3 | |
| 6.4 | Overnight monkey on fresh, mid-season and 32-team-league profiles | 4 | 4 | |
| **Phase 7: smaller wins** |||||
| 7.1 | Profile template generator (past first-run screens, language set) | 3 | 4 | |
| 7.2 | `tools/shot_compare.py`: masked screenshot comparison | 2 | 3 | |
| 7.3 | Nightly `otp_match` across `NHL_DEDICATED_LAG` profiles | 3 | 4 | |

## Status

| Item | State |
|---|---|
| 1.1 | done: failure list in the header of `scripts/e2e/rig/Rig.psm1` (13 modes) |
| 1.2, 1.3, 1.4, 2.1, 2.2, 2.3 | done in `scripts/e2e/rig/Rig.psm1`; self-test `scripts/e2e/rig/test_rig.ps1` passes 16/16 on Windows PowerShell 5.1 (2026-11-27). Used by `menu_monkey.ps1` and `determinism_check.ps1`; also has `Start-RigGame` (one offline copy), `Wait-RigMainMenu`, `Get-RigScreen`, `-FrozenSec` (picture frozen while the log grows) |
| 1.5 (`otp_match.ps1` first) | not started |
| 2.4 | partly: a game killed mid-run fails `menu_monkey.ps1` in 5 s with `repro.txt` (live); a crash file is covered by the self-test only |
| 3.1 | done: `scripts/e2e/run_suite.ps1`, manifest `scripts/e2e/rig/suite.json`, self-test `scripts/e2e/rig/test_run_suite.ps1`. Smoke tier on the dev build: 5/5 PASS in ~6 min (`out\suite\smoke-e2e-1`) |
| 3.2 | done: `tools/analysis/suite_report.py` (JUnit XML, HTML with shots, history + flake rate), self-test `tools/analysis/test_suite_report.py` |
| 3.3, 3.4 | not started (needs the `nhl-rig` runner) |
| 4.1, 4.3 | done: `scripts/e2e/determinism_check.ps1`, in the smoke tier. Seed 1, 30 s of play twice: 840 common ticks identical. A group column differing alone also fails it |
| 6.1 | done: `scripts/e2e/menu_monkey.ps1` + `scripts/e2e/rig/monkey_blocklist.txt`. Seed 3, 300 presses: 16 screens (Play Now flow, manual, pause menu, replay viewer, popups), PASS. Smoke tier 120 presses, nightly 1500 x 3 seeds |
| 6.4 | nightly tier runs the monkey on the one template profile; mid-season / 32-team profiles not made yet (7.1) |

## Order

1. Quick wins: 2.1, 4.1, 2.3, 1.4, 1.2, 5.2.
2. Main bets: 3.3, 5.1, 6.1, 5.3.
3. Later: 7.2, 1.6, 5.8.

## Replay caveats

- A replay is valid only on the build, game files and roster that recorded it.
- Wall-clock reads left in the sim (`documentation/archive/netcode-research/a5-wallclock-readers.md`) can make a replay drift; 5.4 tells a bad replay from a bug.
- A replay shows one copy's view; a desync between players' copies also needs what differed between them (faceoff archives, timing).
- No full emulator save states: the game's own faceoff checkpoint is the practical save state.
