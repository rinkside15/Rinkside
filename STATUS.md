# STATUS: server-hosted netcode (branch custom-spectating)

Updated 2026-11-04. Plan: `docs/netcode-plan.md`, `docs/netcode-plan-detail.md`. Research: `docs/netcode-research/`. Nothing is pushed.

## Done and merged
- **Phase 0 server work:** Blaze security switches; trusted results with retries; relay tick clock, tick log, loss handling and telemetry; match-server live and admin views; website badges; the LagSim/ZamboniSynth rig.
- **Wave 2** (a812bca):
  - `NHL_PROBE=1` (latency, CPU per tick, per-tick digests);
  - determinism switches `NHL_DET_SYNCJOBS`, `_CAMGATE`, `_TICKCLOCK`, `_RNGSEED` and CMake `NHLLEGACY_DET_LOG2`;
  - `NHL_VERSUS_REPEAT=1`;
  - Rust orchestrator M1+M2 (`tools/rinkside-rs`).
- **Wave 3** (0525efa, fb42117):
  - orchestrator drain deploys and tick-log shipping; match-server POST fixes; smoke_boot window fix;
  - rig tools (`scripts/otp_match.ps1`, `tools/digest_compare.py`, `hold_rate.py`, `probe_ticks.py`);
  - a probe digest fix (GameStats holds a heap pointer).

## Phase 1 results (one PC, i7-8700K; raw data in `D:\rinkside-wt\exp\results`)
- **E1, live-play CPU per tick** (optimized, no PGO): 9.5 ms; 14.5 ms with SYNCJOBS; 14.9 ms with all switches.
  - Prediction needs 3.4 ms (tier A) or 6.0 ms (tier B), so both fail today.
  - E1's own 7.5 ms mixed in stoppages; the re-check corrected it.
- **E2:** two copies stayed bit-identical for ~3.2 min of Team Play, with or without the switches. So drift comes from differences between machines. Heap addresses differ between copies.
- **E3:** with `NHL_VERSUS_REPEAT=1` and a 4 s hold on one player, the other played on at 59+ fps and both stayed identical. Without the switch, both froze.
- **Decision (user, 2026-11-04):** keep client-side prediction and make the sim fast enough. The no-prediction fallback is off.

## In progress (workflows, worktrees under `D:\rinkside-wt`)
- **Perf wave 1** (`exp/perf`, `exp/perf-codegen`):
  - live-play profile;
  - A/B of the recompiler's register-as-local options (all off today), PGO and core pinning;
  - a roadmap.
- **Research round 3, done:**
  - `docs/netcode-research/l5-post-hold-silence.md` and `sync-check-silence.md`.
  - The R9 arena design is on `exp/r9-arena`. Its counting build has not run yet.

## Untested
- Everything against real players, production, other PCs, CPU classes and Proton; servers on Linux (publish only); stalls under 1 s during 1 s holds; `test_modern_team_assets.ps1` (needs a game root).

## Known bugs
- **Versus on the relay, after a 4 s outage:** the game's send clock has no floor and its send check ignores a full ring.
  - It bursts ~600 inputs, so both screens run at 2x for ~10 s.
  - Then the held player goes silent for 5-10 s.
  - Fix: clamp the clock and honour the full ring (G1+G2 in the note); not built yet.
- **Versus/HUT:** the client sends every 34 ms against the relay's 33.3 ms tick, so ~2% of ticks miss an input.
- **Match server:** a refused POST with a malformed Content-Length gets no reply.
- **Rig tools:**
  - `digest_compare.py` doesn't flag rows only one copy has, keeps the first duplicate key, and its kickoff guess misfires on long intros;
  - `hold_rate.py` can't see stalls under 1 s;
  - `probe_ticks.py` mixes stoppages in.
- **Pre-existing:**
  - the tunable editor reads record+8 (the type code);
  - a `sync_vote.cpp` comment says 0x83918BF1 (it is 0x83D18BF1);
  - the committed manifest holds a developer's local path.

## Next
1. Read the perf roadmap and build the levers that work. Then prototype the sim arena (exact save/restore).
2. **Needs the user:** a second PC or a Proton machine for cross-PC drift; the blocked V1 note; the other server's CPU (G2); plan decisions (plan section 9).

## Commands
- **C# servers:** pinned deps beside the repo (CI pins). Then `dotnet build tools/blazeserver/BlazeServer.csproj -c Debug` and `powershell -File tools/test_<name>.ps1`.
- **Python and Rust:** `python -m unittest discover -s tools/matchserver`; in `tools/`: `python -m unittest test_digest_compare test_hold_rate test_probe_ticks`; `cd tools/rinkside-rs; cargo test --workspace`.
- **Game:** `BOOTSTRAP.md`, then `scripts\_build_vk_opt.bat configure` and build. Then:
  - `scripts\bench_playnow.ps1 -Env "NHL_PROBE=1"` (CPU bench);
  - `scripts\otp_match.ps1 [-Versus]` (two-copy match);
  - `python tools\digest_compare.py a.csv b.csv`.
