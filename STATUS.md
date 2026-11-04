# STATUS: server-hosted netcode (branch custom-spectating)

Updated 2026-11-04. Plan: `docs/netcode-plan.md` (short) and `docs/netcode-plan-detail.md` (detail). Research: `docs/netcode-research/`. Nothing is pushed.

## Phase 0: Groundwork (in progress)
Done and verified: Windows build, Linux publish (x64 and arm64), every test that can run here, a relay smoke run with ZamboniSynth, and end-to-end checks of the telemetry and live-view contracts.
- **Blaze security** (ZamboniConfig):
  - `EnforceGameManagerRoles` (off, log only) and `RefuseInGameJoins` (off, log only);
  - `RollBackFailedJoins` (on) and `RejectReservedNames` (on).
- **Results:**
  - `GameReportTrust`: participant-only reports and both clubs agreeing. Default `Log`.
  - `ResultRetries` (on): retried result posts with an on-disk queue at `ResultQueuePath`. The match server ignores repeats.
- **Relay** (environment variables):
  - `NHL_DEDICATED_TICKCLOCK=1`: the precise 30 Hz clock. Smoke-run p99 was 34.4 ms against 47.8 ms on the old clock.
  - `NHL_DEDICATED_TICKLOG`, with `_SAMPLE` and `_DAYS`: the tick log.
  - `NHL_DEDICATED_DUPLICATE` and `NHL_DEDICATED_RTT_RESEND`: loss handling.
  - `NHL_DEDICATED_LOBBY_GROUP`: lobby-fragment grouping.
  - The port alert at 80%.
  - Telemetry (`Telemetry`, on).
- **Match server:** `/api/server/telemetry`, connection quality and goal events on live games, an admin view, and upload limits.
- **Website:** connection badges and a goal timeline.
- **Rig:** per-player LagSim profiles, the ZamboniSynth fake-player client, and `tools/rig_report.py`.
- **Build toolchain:** installed. The SDK is built, codegen takes 39 min and the game build 12 min. The dev build boots and renders.

Elsewhere (not merged yet):
- **Rust orchestrator M1** is on `impl/orch-integration`: the end-to-end run passes 91/91 and the Linux tests pass. M2 (an authenticated link, heartbeat, and voiding matches on server loss) is in progress on `impl/orch-m2`.
- **Wave 2** (in progress, `impl/*` worktrees under `D:\rinkside-wt`): the probe build, determinism switches, Versus/HUT repeat-on-late, and two research notes.

## Untested
- Every switch against real players and production. Nothing has run on a live server.
- The servers run on Linux: the publish is tested, running them there is not.
- Real-relay `player_leaving` and `play_started` events; the H2H topology.
- `test_favorite_schedule.ps1` (needs `clang++` on PATH) and `test_modern_team_assets.ps1` (needs a game root).

## Known bugs
- An oversized POST to the match server can get a connection reset instead of a 413 (already there before Phase 0).
- Connection grades show a team only after the end-of-game report (admin view). The live view needs a side from the game client or relay.
- A player can drop out of the quality list for one telemetry interval.
- `tools/smoke_boot.ps1` reports "no main window" while the game is running.
- The tunable editor and runtime dump read record+8, which is the type code, not the value (already there before Phase 0).
- A comment in `src/online/sync_vote.cpp` gives the local-slot byte as 0x83918BF1. It is 0x83D18BF1.

## Next
1. Integrate wave 2, then run the Phase 1 one-PC experiments with two local copies: drift with and without the fixes, CPU per tick, and moving a checkpoint between copies.
2. Needs the user: volunteers for multi-PC tests, a check of the other server's CPU (gate G2), and the decisions in `docs/netcode-plan.md` section 9.

## Commands
- **C# servers:** clone BlazeSDK, ZamboniCommonComponents and ZProtocol beside the repo, at the CI pins in `.github/workflows/ci.yml`. Then run `dotnet build tools/blazeserver/BlazeServer.csproj -c Debug` and `powershell -File tools/test_<name>.ps1`.
- **Python:** `python -m unittest discover -s tools/matchserver -v`
- **Linux publish:** the `blazeserver` job in `.github/workflows/ci.yml` (`dotnet publish -r linux-x64` and `-r linux-arm64`).
- **Relay smoke run:** see `tools/zamboni/README.md` (standalone relays plus ZamboniSynth).
- **Game:** follow `BOOTSTRAP.md`, then `scripts\_game_ffx_build.bat`. Put `amd_fidelityfx_vk.dll` and a `game\` folder beside `out\build\win-amd64-vk-ffx\nhllegacy.exe`, and set `NHL_VK_BACKEND=1`.
