# STATUS: server-hosted netcode (branch custom-spectating)

Updated 2026-11-06. Plan: `docs/netcode-plan.md`, `docs/netcode-plan-detail.md`. Research: `docs/netcode-research/`. Work is pushed to custom-spectating as it goes; CI runs only for master. Master merged in on 2026-11-06 (95a58b7: menu revamp, camera lock).

## Done and merged
- **Phase 0 server work:** Blaze security switches; trusted results with retries; relay tick clock, tick log, loss handling and telemetry; match-server live and admin views; website badges; the LagSim/ZamboniSynth rig.
- **Wave 2** (a812bca): `NHL_PROBE=1` (latency, CPU per tick, per-tick digests); determinism switches `NHL_DET_SYNCJOBS`, `_CAMGATE`, `_TICKCLOCK`, `_RNGSEED` and CMake `NHLLEGACY_DET_LOG2`; `NHL_VERSUS_REPEAT=1`; Rust orchestrator M1+M2 (`tools/rinkside-rs`).
- **Wave 3** (0525efa, fb42117): orchestrator drain deploys and tick-log shipping; match-server POST fixes; smoke_boot window fix; rig tools (`scripts/otp_match.ps1`, `tools/digest_compare.py`, `hold_rate.py`, `probe_ticks.py`); a probe digest fix (GameStats holds a heap pointer).
- **Research round 3:** `l5-post-hold-silence.md` and `sync-check-silence.md`; the R9 arena design is on `exp/r9-arena` (its counting build has not run).
- **Build speed** (0fdba28, `docs/build-speed.md`): every checkout builds through one junction path (`scripts/build_view.ps1`) with shared ccache and ThinLTO caches; a precompiled header for src; line tables only for generated code in dev builds; local git mirrors for glslang and DXC. Exes are byte-identical with the caches on or off.
  - New worktree's first build: opt 563 → 31 s, dev 551 → 24 s; one-line change: opt 186 → 12 s, dev 13.9 → 5.4 s; cold opt 563 → 545 s.
  - Codegen: 963 → ~25 CPU-s with byte-identical output (`sdk/rexglue-codegen-parallel.patch`, applied by `scripts/setup_sdk.ps1`; then rebuild the SDK). This PC's SDK has it: 23 s, all 185 files identical.

## Phase 1 results (one PC, i7-8700K; raw data in `D:\rinkside-wt\exp\results`)
- **E1, live-play CPU per tick** (optimized, no PGO): 9.5 ms; 14.5 ms with SYNCJOBS; 14.9 ms with all switches.
  - Prediction needs 3.4 ms (tier A) or 6.0 ms (tier B), so both fail today. (E1's own 7.5 ms mixed in stoppages; the re-check corrected it.)
- **E2:** two copies stayed bit-identical for ~3.2 min of Team Play, with or without the switches. So drift comes from differences between machines. Heap addresses differ between copies.
- **E3:** with `NHL_VERSUS_REPEAT=1` and a 4 s hold on one player, the other played on at 59+ fps and both stayed identical. Without the switch, both froze.
- **Decision (user, 2026-11-04):** keep client-side prediction and make the sim fast enough. The no-prediction fallback is off.

## In progress (worktrees under `D:\rinkside-wt`)
- **Spectating tests** (branch `integrate/spectating`, plan `docs/spectating-test-plan.md`). Merged here: test speed (369c44c); the two-copy match test is down from 430 s to 173 s. Passing: sections 1-2 (two flaky tests fixed) and 3.1 (players identical from kickoff).
  - **Fixed:** a boot crash in the menu patches (d2564ee); the 20 s sign-in wait (b4de311); the observer walk (first-run, sign-in, join by invite, 500578d); an observer's empty room (071945f); the mint for matches in progress (5aa3469); Apt's movie cache, which kept the menus from ever seeing a state change or a repeated command (1f19b82).
  - **Mid-match join loads the match (verified):** `RSGO` + `StartGame()` skip side select (7ccb653); the relay replays the pre-match lobby once the spectator's game asks (1ced475); the spectator skips the local GameTeam build that crashed it (e78ac73); no "Dynamic Ratings" prompt (c6bf64b).
  - **Live join (on by default, `NHL_LIVE_JOIN=0` off; `docs/spectating-live-join.md`):** players' copies send each faceoff checkpoint to the relay (d6f2b8a); a spectator starts at the latest faceoff and fast-forwards to live; at period ends its FE runs the intermission with A taps and resumes on the players' record (cd7472b, 8a182aa). Website Watch works end to end (ab68a3a, 4415b60, f2946d4, 04735b5). Runs pd-3, pd-4 (one-minute periods): live picture after every period break, digests equal player 1's from the join to the end of play. Rig: `otp_match.ps1 -WatchAt <s>` / `-ObserverJoinAt <s>` / `-PeriodMinutes 1`.
  - **Untested:** the final horn and post-game on a spectator (players reach the box score identically, perf-lock-1), shootouts, a player pausing mid-period, Versus/HUT, the in-game spectate list, other PCs, catch-up on a PC not running 3 copies. Risk: a spectator still on an intermission screen when the players resume would stay paused (no fallback now). 3.2 (an observer joined before kickoff) is still ejected; only the rig's mint reaches it. Cosmetic: "Number of Pauses Remaining" shows on spectators in stoppages; the rig's game root lacks the spectate texts (raw `RS_` keys).
- **CPU (merged 5cc1f76; `docs/perf-cpu-notes.md`; this PC's SDK patched and codegen rerun; merge-1: spectated match identical across a period break):** ~25% of the sim tick waited on the recompiler's global lock, which `mfmsr` took just to read a counter. With a thread-local depth (an SDK template patch) the tick drops 12-14% (60 fps 8.2 → 7.1 ms; uncapped 10.0 → 8.8 ms), and a full two-copy match stayed identical. Menus draw ~143 fps instead of ~300. Two spinning threads fixed (SDK timer thread on the 1 ms timer; the render thread's GPU poll), plus lock-free free-list pushes: 60 fps gameplay 3.7 → 2.0 cores, sim tick p95 −12%, two copies identical over 150 s. The pad-answer reuse showed no gain in the bench (its scripted pad may bypass it). Other machines: run `scripts\setup_sdk.ps1`, rebuild/install the SDK, rerun codegen. The rig runs test copies at 60 fps (`NHL_FPS_CAP`); the launcher keeps its own setting (user, 2026-11-06).
- **Staging (branch `staging`; `tools/deploy/staging/README.md` there):** phase 1 done: CI runs only for staging and master, now with the tools tests and a Windows job (C# ranked display). Phase 2 done: staging servers on the user's VPS (Docker Compose behind its Caddy, DNS-only record); pushes to staging that touch the servers deploy through a forced-command SSH key with a health check and rollback (deployed 2026-11-07, HTTPS API answers). The VPS host's (IONOS) firewall now allows TCP 42124/16767 and UDP 47801, 17600-17619 (user, 2026-11-06; checked from outside). Phase 3 done: `scripts\stage.ps1` (`release.ps1 -NoPublish` with `NHL_STAGING_URL`, then `publish_update.ps1 -Root` into the VPS's staging folder; publishing tested with a dummy release, a full build not yet run). Phase 4 done: staging /updates goes through Caddy forward_auth to `/api/auth/dev` (verified: 401 signed out, 403 non-dev, 200 dev); the Rust launcher sends its token with updates and shows devs "Use the staging server" once production's match server has `/opt/nhl/staging.url` and this code (launcher UI not yet seen running); it updates right after a switch, and devs keep their main account (staging's `/api/auth/main` has the main server vouch for the session). Production runs #115's matchserver.py with /opt/nhl/staging.url since 2026-11-07 03:19 UTC (user-approved, 10-min warning; backups `matchserver.py.bak-20261106`, `/root/nhl-match.service.bak-20261106`); Custom has the dev role. Test launcher: `D:\rinkside-wt\launcher-test` (`RINKSIDE_CONFIG_DIR`). PR #115 brings just the launcher and server side to master. Production is read-only for me unless the user says. Blocked: the org's Actions minutes/spending limit (no job starts) and full artifact storage; deployed by hand meanwhile. Game builds stay manual (no runner on the user's PC).
- **Paused:** perf wave 1 (`exp/perf`, `exp/perf-codegen`: register-as-local A/B, PGO, pinning), R9 arena counts, the versus G1+G2 fix, relay input checks.

## Untested
- Everything against real players, production, other PCs, CPU classes and Proton; servers on Linux (publish only); stalls under 1 s during 1 s holds; `test_modern_team_assets.ps1` (needs a game root).
- Build speed: a full PGO build with the new scripts; several builds queued on one view.

## Known bugs
- **Versus on the relay, after a 4 s outage:** the game's send clock has no floor and ignores a full send ring. It bursts ~600 inputs, so both screens run at 2x for ~10 s, then the held player goes silent for 5-10 s. Fix: clamp the clock and honour the full ring (G1+G2 in the note); not built yet.
- **Versus/HUT:** the client sends every 34 ms against the relay's 33.3 ms tick, so ~2% of ticks miss an input.
- **Versus two-copy match:** player 2 often gets "This game session is no longer available" right after joining (5 of 7 runs on 2026-11-04, the old script too). Cause unknown.
- **Fast boot** (`NHL_FAST_BOOT`, off by default) never resets the clock for a profile that hasn't finished the first-run prompts. A fix is uncommitted in the `ts-launch` worktree, untested.
- **Players diverged once** at +6 min (relay-7, record 11114, under heavy CPU load from builds); not seen in 8 other runs today.
- **Match server:** a refused POST with a malformed Content-Length gets no reply.
- **Build view:** `ninja` or `cmake --build` run by hand builds whichever checkout the view points at; script arguments containing spaces break; a checkout on C: can't create the default lock file at the drive root.
- **Rig tools:**
  - `digest_compare.py` doesn't flag rows only one copy has, and its kickoff guess misfires on long intros;
  - `hold_rate.py` can't see stalls under 1 s; `probe_ticks.py` mixes stoppages in.
- **Pre-existing:** the tunable editor reads record+8 (the type code); a `sync_vote.cpp` comment says 0x83918BF1 (it is 0x83D18BF1); the committed manifest holds a developer's local path.

## Next
1. On a quiet PC: time the merged test-speed build, then merge. User decisions (2026-11-12): fast boot stays off by default; the language is remembered (branch `feat/remember-language`: `<user data>\language.txt`, picker skipped, RinkSide menu > Graphics > Language > "Ask at launch"; `docs/launch-speed.md`). Open: the match's play length. Then the global-lock fix.
2. Read the perf roadmap and build the levers that work. Then prototype the sim arena (exact save/restore).
3. **Needs the user:** a second PC or a Proton machine for cross-PC drift; the blocked V1 note; the other server's CPU (G2); plan decisions (plan section 9).

## Commands
- **C# servers:** pinned deps beside the repo (CI pins). Then `dotnet build tools/blazeserver/BlazeServer.csproj -c Debug` and `powershell -File tools/test_<name>.ps1`.
- **Python and Rust:** `python -m unittest discover -s tools/matchserver`; in `tools/`: `python -m unittest test_digest_compare test_probe_ticks`; `cd tools/rinkside-rs; cargo test --workspace`.
- **Game:** `BOOTSTRAP.md`, then `scripts\_build_vk_opt.bat configure` and build. Caches live in `RINKSIDE_CACHE_DIR` and builds go through `RINKSIDE_BUILD_VIEW` (`docs/build-speed.md`); a build dir made before the view keeps building in place until it is deleted once. Then:
  - `scripts\bench_playnow.ps1 -Env "NHL_PROBE=1"` (CPU bench); `scripts\language_test.ps1 -GameRoot <game> -Dir <dir>` (language remembered);
  - `scripts\otp_match.ps1 [-Versus]` (two-copy match);
  - `python tools\digest_compare.py a.csv b.csv`.
