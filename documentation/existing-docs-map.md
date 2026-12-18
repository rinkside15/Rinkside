# Map of the older docs (the former docs/ and root .md files)

The former `docs/` folder and the root `STATUS.md`, `BOOTSTRAP.md` and `DEV-README.md` were moved on 2026-12-06:
feature notes into the topic folders here (`online/`, `game/`, `workflows/`, `servers/`, `re/`), `BOOTSTRAP.md` to
`bootstrap.md`, the NHL 12 reference to `reference/`, and the rest (plans, prompts, handoffs, logs, `STATUS.md`,
`DEV-README.md`) to `archive/`. The paths below are the current ones.

This is a one-line-per-file index of every document that existed before the `documentation/` folder:
the root files (`README.md`, `documentation/archive/status-2026-11-29.md`, `documentation/bootstrap.md`, `documentation/archive/dev-readme.md`, `CLAUDE.md`, `AGENTS.md`) and everything under `docs/`
(including `documentation/archive/netcode-research/` and `documentation/reference/nhl12-decomp-reference/`). Each entry says what the file covers,
its kind, and which `documentation/` file now covers the same topic. Classifications were made from each file's
opening text and its date/status banner; a file marked "(not fully read)" was judged from its header and size only.

Kind legend:
- **CURRENT** = describes code that exists on the branch (trust it, but verify symbols).
- **DESIGN** = plan or spec; may be built, partly built, or abandoned (check the banner).
- **HISTORY** = log, handoff, or kickoff prompt from a finished session; useful for "why", not "how".
- **RESEARCH** = static reverse-engineering notes or measurements; facts about the original game, not about our code.
- **REF** = reference data or tables.

Stale (flagged) docs are listed in "Docs that contradict current code" near the end.

## Where is ...

| Looking for | Start here |
|---|---|
| What is current for the renderer and build | `documentation/archive/current-status.md` (but see staleness flags), then `documentation/renderer.md`, `documentation/build-and-sdk.md` |
| Latest project state, bugs, next steps | `documentation/archive/status-2026-11-29.md` (root; the only doc that is updated every phase) |
| First-time machine setup | `documentation/bootstrap.md`, `documentation/build-and-sdk.md` |
| Netcode design (server-hosted matches, relay, prediction) | `documentation/archive/netcode-plan.md` (short), `documentation/archive/netcode-plan-detail.md` (long), `documentation/game/simulation-and-netplay.md` |
| Facts about the original game's simulation (addresses, objects) | `documentation/archive/netcode-research/*` and `documentation/reference/nhl12-decomp-reference/*` (see sections below), `documentation/re/function-index.md` |
| Spectating | `documentation/online/spectating-design.md`, `documentation/online/spectating-live-join.md`, `documentation/online/spectate-ui.md`, `documentation/archive/netcode-research/observer-spec.md`; consolidated in `documentation/online/spectating.md` |
| Build speed, caches, build view | `docs/build-speed*.md`; `documentation/build-and-sdk.md` |
| Test rigs and test speed | `docs/test-speed*.md`, `documentation/workflows/launch-speed.md`, `documentation/online/spectating-test-plan.md`; `documentation/workflows/testing-and-rigs.md` |
| Deploy / staging / blue-green | `documentation/archive/status-2026-11-29.md` (staging and blue/green bullets), `tools/deploy/README.md` (outside docs/); `documentation/workflows/deploy-and-operations.md` |
| Old renderer experiments (plume, high-cut, beta D3D12) | the `highcut-*`, `plume-*`, `f3/f5-*`, `mt-*` docs below; all superseded, see `documentation/renderer.md` |
| Game-mode features (GMC 32 teams, EASHL, chat, voice, favourite team) | feature docs under "Feature docs", then `documentation/online/gm-connected.md`, `documentation/online/client-online.md`, `documentation/game/frontend-and-assets.md` |

## Root files

| File | Covers | Kind | Covered by |
|---|---|---|---|
| `README.md` | End-user overview: what the port is, requirements, install via `nhl-legacy-builder`, legal, Linux pointer. Link to Releases points at the upstream public repo. | CURRENT (user-facing) | `documentation/launcher-and-release.md`, `documentation/architecture.md` |
| `documentation/archive/status-2026-11-29.md` | Phase status of the server-hosted netcode work on branch `custom-spectating`: done/merged, Phase 1 numbers (E1-E3), in-progress worktrees (spectating tests, CPU, staging, blue/green), untested items, known bugs, next steps, commands. Dated 2026-11-06 with later edits. Has the most reliable list of known bugs. | CURRENT (changes often) | `documentation/architecture.md`, `documentation/game/simulation-and-netplay.md`, `documentation/workflows/*` |
| `documentation/bootstrap.md` | Clean-machine setup: ReXGlue SDK pinned to `bd9b5191` via `tools/build/setup_sdk.ps1`, title patch `tools/sdk/rexglue-vulkan-nhl-legacy-bd9b519.patch`, toolchain list, ordered build steps, optimized/PGO builds, "known deltas" (color grade no-op, optional `tdb-rx2-ffi`). | CURRENT | `documentation/build-and-sdk.md` |
| `documentation/archive/dev-readme.md` | Developer guide: repo layout, dev build, optimized/PGO builds, `package.ps1` release, builder end-user flow, gotchas (FFX DLL `0xC0000135`, `wmain`, gated tests, reference-only high-cut). Written for the original dev's machine (`E:\Tools\...`, `H:\...`); documentation/bootstrap.md supersedes its paths. | CURRENT but path-stale | `documentation/build-and-sdk.md`, `documentation/launcher-and-release.md` |
| `CLAUDE.md` | One line: `@AGENTS.md` (imports it). | CURRENT | n/a |
| `AGENTS.md` | Agent rules: no unit tests written after code; prefer E2E tests producing a repeatable artifact; for isolated tests write the failure modes first. | CURRENT (policy) | `documentation/workflows/testing-and-rigs.md` |

## docs/ -- status, build and perf

| File | Covers | Kind | Covered by |
|---|---|---|---|
| `documentation/archive/current-status.md` | 2026-06-16/17 decision: SDK-native Vulkan `fsi` backend is the baseline; `NhlVkCommandProcessor` in `shared/renderer/core/nhl_vk_backend.cpp`; `NHL_VK_BACKEND=1`, `NHL_VK_RT_PATH` (says default `fsi`; do not use `rov`/`rtv`); canonical `-vk-ffx` build; superseded high-cut/beta. Paths are the old `E:\` tree. The RT-path default is stale: code now defaults to host render targets (`fbo`), see flag 11. | CURRENT (renderer facts) / path-stale, RT default stale | `documentation/renderer.md`, `documentation/build-and-sdk.md` |
| `documentation/workflows/build-speed.md` | One build path ("view") and shared ccache/ThinLTO caches (`RINKSIDE_CACHE_DIR`, `RINKSIDE_BUILD_VIEW`, `tools/build/build_view.ps1`), precompiled header, line tables. | CURRENT | `documentation/build-and-sdk.md` |
| `documentation/workflows/build-speed-codegen.md` | Why `rexglue codegen` took 18-39 min (two all-pairs scans) and the fix in `tools/sdk/rexglue-codegen-parallel.patch` (name is historical; nothing is parallel). | CURRENT | `documentation/build-and-sdk.md` |
| `documentation/workflows/build-speed-src.md` | Measurements of the `src/` compile and the dev build (2026-11-04, worktree `bs-src`). | HISTORY/measurements | `documentation/build-and-sdk.md` |
| `documentation/archive/cpu-perf-optimization-plan.md` | Phased plan for six CPU draw-submission optimizations (draw-bound, "GPU Commands" worker). Plan from the plume/Vulkan period. | DESIGN (old) | `documentation/renderer.md` |
| `documentation/archive/perf-cpu-notes.md` | CPU levers from code and profiles (`exp/perf-cpu`), then measurements: global recompiler lock, spinning threads, lock-free free lists; basis of `tools/sdk/rexglue-global-lock-depth.patch`. | CURRENT (measured) | `documentation/build-and-sdk.md`, `documentation/game/simulation-and-netplay.md` |
| `documentation/archive/perf-ceiling-architectural-review-prompt.md` | Kickoff prompt to challenge the plume performance ceiling. | HISTORY (prompt) | n/a |
| `documentation/archive/online-fps-pacing-audit.md` | Static audit (2026-10-25) of online FPS/pacing on Vulkan FSI; no run. | RESEARCH | `documentation/game/simulation-and-netplay.md` |
| `documentation/workflows/launch-speed.md` | Launch-to-main-menu timing, where time goes, changes on `exp/launch-speed`; fast boot (`NHL_FAST_BOOT`, off by default) and remembered language (`language.txt`). | CURRENT | `documentation/workflows/testing-and-rigs.md`, `documentation/game/frontend-and-assets.md` |
| `documentation/workflows/test-speed.md` | Index of the three test-speed tracks merged on `integrate/test-speed`. | CURRENT | `documentation/workflows/testing-and-rigs.md` |
| `documentation/workflows/test-speed-bench.md` | `tools/e2e/bench_playnow.ps1` CPU-per-tick benchmark, fast path vs `-Classic`. | CURRENT | `documentation/workflows/testing-and-rigs.md` |
| `documentation/workflows/test-speed-online.md` | Faster two-copy match runs with `tools/e2e/otp_match.ps1` (Team Play default, `-Versus`), digest compare. | CURRENT | `documentation/workflows/testing-and-rigs.md` |
| `documentation/linux.md` | Running the Windows build on Linux/Steam Deck through Proton 11.0; community guides. | CURRENT (community-tested) | `documentation/launcher-and-release.md` |
| `documentation/archive/fidelityfx-enablement-notes.md` | How FSR/CAS was enabled with a prebuilt `amd_fidelityfx_vk.dll` (in-tree FFX build is incompatible with clang/Ninja). | CURRENT (explains `_ffx_dll_build.bat`) | `documentation/build-and-sdk.md`, `documentation/renderer.md` |
| `documentation/archive/rexglue-vulkan-nhl-legacy.patch` | Original (historical) SDK title patch. The canonical one that applies to public `bd9b5191` is `tools/sdk/rexglue-vulkan-nhl-legacy-bd9b519.patch` (per documentation/bootstrap.md). | HISTORY/REF | `documentation/build-and-sdk.md` |
| `documentation/archive/plume-readback-patch.md` | Two uncommitted edits to gitignored `third_party/plume/plume_vulkan.cpp` for the C-5g readback. | HISTORY (reference-only path) | `documentation/renderer.md` |

## docs/ -- netcode, online and feature docs

| File | Covers | Kind | Covered by |
|---|---|---|---|
| `documentation/archive/netcode-plan.md` | Short plan: a server runs every online match, keeps the clock, orders inputs; headless game copy; experiments referenced as [R2] etc. Opens with "Nothing is built" (stale, see flags). | DESIGN | `documentation/game/simulation-and-netplay.md`, `documentation/servers/matchserver.md` |
| `documentation/archive/netcode-plan-detail.md` (1088 lines) | Engineering detail of the same plan; section 8.1 defines every experiment ID (R, D, A, F, L, S, V, B). Opens "design only, no code" (stale). | DESIGN | same |
| `documentation/servers/orchestrator-design.md` | Rust orchestrator (`online/rust`) design: running game copies, drain deploys; plan references into netcode-plan-detail. Opens "No code yet" but M1+M2 are built per documentation/archive/status-2026-11-29.md. | DESIGN (partly built) | `documentation/workflows/deploy-and-operations.md` |
| `documentation/online/spectating-design.md` | Spectating overview: in-game (contract C8, `online/client/observer*`), website Watch (C10), website live rink; zero delay. Opens "Nothing here has been run yet" (stale versus documentation/archive/status-2026-11-29.md). | DESIGN/CURRENT mix | `documentation/online/spectating.md` |
| `documentation/online/spectating-live-join.md` | Live mid-match join at a faceoff (`NHL_LIVE_JOIN`, on by default; `online/client/spectating/observer_join.cpp`); phases and "As built". | CURRENT (design + as built) | `documentation/online/spectating.md` |
| `documentation/online/spectate-ui.md` | Spectator's front end (branch `exp/spectate-ui`): game browser, Watch, scorebug notice. | CURRENT | `documentation/online/spectating.md`, `documentation/game/frontend-and-assets.md` |
| `documentation/online/spectating-test-plan.md` | Ordered test plan for everything on `integrate/spectating`; hypotheses H-numbers. | DESIGN (test plan) | `documentation/workflows/testing-and-rigs.md` |
| `documentation/online/community-lobby.md` | EASHL > Lobby: EA's OSDK lobby (rooms, chat, games from rooms) reused by RinkSide. | CURRENT | `documentation/online/client-online.md`, `documentation/servers/blaze.md` |
| `documentation/online/eashl-3v3.md` | EASHL 3-on-3 Team Play format (Club Rules). | CURRENT | `documentation/online/client-online.md` |
| `documentation/online/in-game-chat.md` | Global and Game chat rooms; `/api/chat` on the match server. | CURRENT | `documentation/online/client-online.md`, `documentation/servers/matchserver.md` |
| `documentation/online/voice-chat.md` | In-game voice (open mic/push-to-talk, F1 menu page). | CURRENT | `documentation/online/client-online.md` |
| `documentation/online/ranked-team-select-elo.md` | Team-select names show `gamertag [ELO: n]` from the `RS_displayName` attribute. | CURRENT | `documentation/online/client-online.md` |
| `documentation/online/gmc-32-teams.md` | GM Connected with 32 teams and the 2026-27 schedule; league code has room for 30 teams; patched via `online/client/gmc32*`. | CURRENT | `documentation/online/gm-connected.md` |
| `documentation/game/favorite-team-tile.md` | Live favourite-team NHL schedule in the main-menu TV tile (`mcTeamMatchupContent`). | CURRENT | `documentation/game/frontend-and-assets.md` |
| `documentation/game/modern-favorite-teams.md` | Seattle, Vegas, Utah in the favourite carousel. | CURRENT | `documentation/game/frontend-and-assets.md` |
| `documentation/archive/tier1-backend-build-order.md` | "Tier-1 parity backend" scoping for a self-owned renderer; no code at time of writing. | DESIGN (superseded) | `documentation/renderer.md` |

## docs/ -- engine data and reverse engineering of the game

| File | Covers | Kind | Covered by |
|---|---|---|---|
| `documentation/game/franchise-injuries-reference.md` | Injury system RE (`ai/injury.cpp`, frontend `leaguelogic`). | RESEARCH | `documentation/re/function-index.md` |
| `documentation/archive/sim-engine-re-plan.md` | RE plan for the season/franchise sim engine and draftee scaling/progression questions. | DESIGN (RE plan) | `documentation/re/function-index.md` |
| `documentation/archive/engine-settings-editor-plan.md` | Inventory of engine tunables and an editor plan (2026-06-17). | DESIGN | `documentation/tools/python-tools.md` |
| `tools/tunables/data/tunables_schema.json`, `.tsv`, `.auto.json` | Machine-readable schema of the ~12,000 engine tunables (name, panel, label, type, widget, help). | REF (data) | `documentation/tools/python-tools.md` |
| `tools/tunables/data/tunable_values_runtime.json`, `.txt` | Runtime scan of tunable values from the mapped image (12,098 enumerated). Header of `.txt` notes values are "candidates". The old bug of the tunable editor reading record+8 (the type code) is fixed (commit 7feaa95). | REF (data) | `documentation/tools/python-tools.md` |
| `documentation/re/evidence/franchise_re_strings.txt` | Guest address -> string list for franchise-related strings (e.g. 0x82002FF0). | REF (data) | `documentation/re/function-index.md` |
| `documentation/archive/phase0-d3d9-hookability.md` | Gate: are D3D9 calls out-of-line and hookable? (yes for 181 functions); companion `documentation/archive/phase0-d3d9-entry-points.txt` lists them (GFX TU `nhllegacy_recomp.31.cpp`, labels heuristic). | RESEARCH | `documentation/re/hooking-guide.md`, `documentation/renderer.md` |
| `documentation/re/stick-widen-experiment.md` | Experiment: does the engine read the equipment `stick` field as 8 bits (expanding sticks past 128). | RESEARCH | `documentation/game/frontend-and-assets.md` |
| `documentation/archive/vp6-fork-investigation.md` | VP6 movie corruption investigation (2026-07-06); led to the host-decode (`ffmpeg.exe`) bridge listed in README.md. Also records the `bcctr` tail-recovery codegen patch. | HISTORY (resolved by host decode) | `documentation/game/frontend-and-assets.md`, `documentation/build-and-sdk.md` |

## documentation/archive/netcode-research/ (static RE of the original game's simulation; nothing run)

Addresses are guest addresses. Claims carry confidence labels. `facts.md` and `errata.md` are the entry points; later verified notes override digests.
Covered overall by `documentation/game/simulation-and-netplay.md` and `documentation/re/function-index.md`.

| File | Covers |
|---|---|
| `facts.md` | Requirements and verified facts condensed from two research rounds; points to the digests. Read first. |
| `errata.md` | Corrections (e.g. digest-3 claim P7: the tPuck at `*0x83C1D274` does not hold position/velocity/carrier). |
| `digest-1a.txt` | Checkpoint (MilestoneManager), drift, mid-match join. |
| `digest-1b.txt` | Slots, inputs, servers. |
| `digest-2a.txt`, `digest-2b.txt` | Second research round digests (not opened in detail). |
| `digest-3.txt` | The simulation map (tick, inputs, SitcomData, etc.); referenced by most notes. |
| `observer-spec.md` | Observer v1 spec: a hidden copy plays a relay-hosted Team Play match from the relay's input stream; contracts C1..C10; three parallel implementers. Basis of `online/client/observer*`. |
| `a1-a2-observer-role.md` | The observer role (game/OnlineGame/setup objects, member counts). |
| `a5-wallclock-readers.md` | Wall-clock readers on the sim path. |
| `a8-camera-gating.md` | Camera gating of human input (NHLCameras `*0x83B6DD00`). |
| `d11-job-census.md` | Job census for one sim pass (NhlJobManager `*0x83BF91A0`, set in `sub_82E58870`). |
| `d4-d5-gpu-fps-channels.md` | Can rendering or frame rate change simulation results? (A ticks vs B ticks). |
| `f1-f2-d10-faceoff.md` | Milestone timing and the faceoff reseed. |
| `f3-c1-faceoff-rederive.md` | What a faceoff restore re-derives; when to hash/send the milestone. |
| `f5-forced-faceoff-join.md` | Forcing a drifted/early/joining copy into a faceoff at the barrier-exit record. |
| `l5-versus-empty.md` | Versus/HUT on the relay without freezes; "not independently verified". |
| `l5-post-hold-silence.md` | Why a held Versus player goes silent after the hold (status: not committed at writing). |
| `r4-r5-resim-side-effects.md` | Side effects of re-simulating ticks. |
| `r6-render-reads.md` | What the render thread reads of sim state. |
| `r8-feeder-seam.md` | The comm-bypassing feeder seam (where inputs enter the sim). |
| `r9-alloc-census.md` | Allocation census for a simulation arena (SimulationContext `*0x83C1E89C`). |
| `s2-a3-spectator-frames.md` | Frames-first spectating from the replay stream (ReplayModule `*0x83C31E9C`). |
| `sync-check-silence.md` | Why `[sync-check]`/`[sync-vote]` left no trace in E2/E3; reads `online/client/netplay/sync_vote.cpp`. documentation/archive/status-2026-11-29.md notes a comment there says 0x83918BF1 (should be 0x83D18BF1). |

## documentation/reference/nhl12-decomp-reference/ (inherited from the sibling NHL 12 recomp project)

Imported reference for the NHL 12 binary (`nhlzf.exe`, 103,714 functions all named `sub_<addr>`), written 2026-06. NHL Legacy is a related EA Canada hockey title with the same engine family; addresses and many module names differ between NHL 12 and the Legacy image, so use these for method, module layout and naming, not for Legacy addresses (inferred from the README framing and "nhlzf.exe" naming). Most subsystem pages are marked partial/UNKNOWN and many behaviours are INFERRED from filenames. Evidence tags: `[P4]` Perforce path strings, `[RTTI]`, `[IMP]` imports, `[RT]` runtime observations. Covered overall by `documentation/re/function-index.md` and `documentation/re/hooking-guide.md`.

| File | Covers | Kind |
|---|---|---|
| `README.md` | What the codebase is, evidence tags, confidence conventions, index of the tree. | REF |
| `HANDOFF.md` | NHL12 recomp Phase 4 handoff (2026-06-13): adopt RexGlue's own codegen and runtime; blocked on cache data. | HISTORY |
| `architecture/overview.md`, `main-loop.md`, `memory.md`, `threading.md` | Boot-to-gameplay structure; thread topology; allocator framework; sync hazards. Partial. | RESEARCH |
| `assets/asset-pipeline.md`, `asset_formats.md` | `.big` archives, cache, streaming; disc magic-byte survey. | RESEARCH |
| `animation/animation-system.md`, `cba-format.md`, `CONTINUE-anim-decode.md` | Animation; `.cba` bundle format (`gamedata/anim/anim.cba` in `data0.big`); continuation prompt for the decode. `shared/media/anim_decode.*` and `tools/re/cba_parse.py` relate to this. | RESEARCH |
| `audio/audio-system.md` | RenderWare Audio Core (`rwaudiocore 6.02`). | RESEARCH |
| `gameplay/ai.md`, `core-systems.md`, `goalies.md`, `puck-physics.md`, `rules.md`, `skating.md`, `physics/collision.md` | Gameplay packages under `internal/nhlgameplay`; mostly inferred from file names. | RESEARCH (inferred) |
| `graphics/cameras.md`, `rendering-pipeline.md`, `shaders-materials.md`, `textures-and-shaders-feeding.md` | Graphics system; the last explains the equipment texture/shader feeding and the green/black speckle root cause. | RESEARCH |
| `maps/codebase-map.md` | Module/package structure from embedded Perforce paths ("most useful artifact"). | REF |
| `maps/function-index.md`, `global-state.md`, `glossary.md` | Method for navigating `sub_` functions; globals; glossary. | REF |
| `quirks/gotchas.md`, `magic-values.md` | Fragile systems and hard-coded constants. | REF |
| `recompilation/rexglue-runtime.md`, `xenondecomp-notes.md` | RexGlue v0.8.0 platform layer; PPC to C++ translation (highest confidence part). | REF |
| `save-load/serialization.md`, `ui/frontend.md`, `unknowns/open-questions.md` | Save/load and frontend (mostly unknown); RE backlog. | RESEARCH |
| `xex_analysis.md`, `jump_tables.md`, `kernel_imports.md` (+ `kernel_imports.csv`), `phase2_notes.md`, `dup_bases.txt`, `disc_inventory.csv` | XEX parsing, EA jump-table patterns, 317 kernel/XAM imports, first-link codegen gap inventory, disc file inventory. | REF |
| `editplayer-equipment-enumeration.md` | Edit-Player equipment enumeration (sticks first); runtime confirmation pending at writing. | RESEARCH |
| `re/equipment-recolor/README.md`, `cz-material-functions.md` | Map and disassembly of the colour-zone recolor material functions. | RESEARCH |
| `nhl12_crash_debugging.md`, `nhl12_equipment_db_color_notes.md`, `nhl12_renderer_regression_guardrails.md`, `nhl12_renderer_system_notes.md` (906 lines), `renderer_investigation_blue_texture_bug.md`, `nhl12_vp6_green_video_fix_plan.md` | NHL 12-era renderer, crash, colour and VP6 notes (2026-06-14/15). The crash note names `tools\enable_nhl12_crash_dumps.ps1`; the repo's script is `tools/re/enable_crash_dumps.ps1`. | HISTORY/RESEARCH |
| `tools/` (`xexinfo.py`, `xdvdfs.py`, `unpack_big.py`, `ea_jumptables.py`, `scan_jumptables.py`, `list_imports.py`, `find_gap_functions.py`, `fix_function_bounds.py`, `gen_runtime_tables.py`, `nhl12_texture_proof.py`, `xexdump/xexdump.cpp`, `data/*.inc`, `rexenv.bat`, `capture_window.ps1` ...) | Scripts used by the NHL 12 project. A `__pycache__` is checked in. Not the same as the repo's top-level `tools/`. | REF (scripts) |
| `Conversation WIth Claude.md` | A pasted chat transcript about a Debug-vs-Release colour bug; no structure. | HISTORY (noise) |

## docs/ -- renderer history (high-cut, plume, beta D3D12, EDRAM)

All of these precede or are superseded by the 2026-06-16 decision in `documentation/archive/current-status.md` (SDK-native Vulkan backend; its `fsi` default was later changed to `fbo`, see flag 11). The code they describe (`shared/gpu/hooks/`, `NHL_HIGHCUT*` in `shared/renderer/core/nhl_command_processor.cpp`, `NHL_BACKEND=beta` in `shared/app/nhllegacy_app.h`) is still compiled but env-gated; `documentation/archive/dev-readme.md` calls it reference-only. Covered by `documentation/renderer.md`.

| File | Covers | Kind |
|---|---|---|
| `high-cut-pivot-and-tiling-investigation.md` | 2026-06-10 pivot from rexglue/EDRAM toward owning the D3D9 translation; how the game tiles. | HISTORY |
| `highcut-hybrid-kickoff.md`, `highcut-c-plume-renderer-plan.md`, `highcut-m0-vendoring.md`, `highcut-m1-tap-correlation.md` | Hybrid high-cut plan, plume vendoring/licence review, D3D9-hook seam on the live game. | DESIGN/HISTORY |
| `highcut-h1-resource-graph.md`, `highcut-h2-plume-present.md`, `highcut-h3-flat-rt.md`, `highcut-h3-renderdoc-checklist.md` | Milestones H-1 (resource graph), H-2 (plume present at `sub_827F1C88`), H-3 (flat RTs). | HISTORY |
| `h3-3d-geometry-parity-plan.md`, `highcut-player-render-planning-prompt.md`, `renderdoc-hostrt-geometry-investigation.md` | Beta backend: make 3D player geometry appear. | HISTORY |
| `highcut-c4-textures-prompt.md`, `highcut-c5-restart-prompt.md`, `highcut-c5c-depth-stencil-prompt.md`, `highcut-c5d-per-surface-prompt.md`, `highcut-c5-jersey-numbers-prompt.md`, `highcut-c5g-jersey-numbers-next.md`, `highcut-c6-live-cache-prompt.md`, `highcut-composition-phase-next.md`, `highcut-live-takeover-restart-prompt.md`, `highcut-p2b-translator-port-prompt.md` | Kickoff prompts for plume steps C-4 to C-6, composition, translator port. The jersey-number docs carry a RESOLUTION/UPDATE banner at the top that overrides their body (sampler bug, not CLAMP). | HISTORY (prompts) |
| `plume-exclusive-pivot-plan.md`, `f3-live-draw-tap-plan.md`, `f3-handoff-next-session.md`, `f5-handoff-next-session.md` | 2026-06-22 plan to divorce from EDRAM with an exclusive plume renderer; F-3/F-5 handoffs. The pivot plan says it reverses the 2026-06-16 baseline; current code still runs the SDK-native Vulkan backend by default (`shared/app/nhllegacy_app.h`). | DESIGN (not adopted, as far as current-status.md shows) |
| `mt-command-recording-handoff.md`, `mt-producer-stage1-plan.md` | Multi-threaded command recording: spike result NO-GO (2026-06-22) for #6, then a stage-1 producer plan gated by `NHL_HIGHCUT_MT_PRODUCER`. | HISTORY |
| `faithful-edram-fold-handoff.md`, `edram-readback-instrument-prompt.md`, `rexglue-source-gpu-texture-fix-prompt.md`, `nhl12-handoff-expadjust-fetchconstant-bug.md` | EDRAM fold / readback / equipment texture / the `exp_adjust` fetch-constant bug in the shared translator (fix is in the SDK patch). | HISTORY |
| `vulkan-rov-backend-spike-prompt.md`, `vulkan-rov-backend-spike-findings.md`, `vulkan-migration-plan.md`, `vulkan-enhancements-kickoff-prompt.md` | The spike (verdict GO, parity 2026-06-16), what carries over, and the enhancements kickoff. `vulkan-migration-plan.md` still tracks the open items (jersey numbers D3, lighting/shading D4). | HISTORY, with `vulkan-migration-plan.md` semi-current |

## docs/ -- process and agent-coordination

| File | Covers | Kind | Covered by |
|---|---|---|---|
| `documentation/archive/agent-coordination-handoff.md` (843 lines) | Shared Codex/Claude ledger, last updated 2026-06-10. | HISTORY | n/a |
| `documentation/archive/codex-onboarding.md` | Onboarding of a secondary agent (Codex) to the project. Pre-dates the Vulkan baseline and the online work. | HISTORY (stale) | `documentation/architecture.md` |
| `documentation/archive/codebase-audit-prompt.md`, `documentation/archive/codebase-audit-findings.md` | Audit of the beta backend and support code (2026-06-10), recorded judgments. | HISTORY | `documentation/game/probes-and-diagnostics.md` |

## Docs that contradict current code or each other (flags)

These were noticed from banners and cross-checks, not by auditing every sentence.

1. `documentation/archive/netcode-plan.md`, `documentation/archive/netcode-plan-detail.md`, `documentation/servers/orchestrator-design.md` open with "Nothing is built / no code yet". `documentation/archive/status-2026-11-29.md` records Phase 0 server work, wave 2/3 probe and determinism switches, and orchestrator M1+M2 as merged. Treat them as design, and read `documentation/archive/status-2026-11-29.md` for what exists.
2. `documentation/online/spectating-design.md` says "Nothing here has been run yet". `documentation/archive/status-2026-11-29.md` and `documentation/online/spectating-live-join.md` record runs (pd-3, pd-4, relay-1, website Watch end to end).
3. `documentation/archive/current-status.md` and `documentation/archive/dev-readme.md` use the original developer's paths (`E:\Tools\rexglue-sdk\src`, `E:\Repositories\nhl-legacy-recomp`, `H:\...`). `documentation/bootstrap.md` replaces them with `tools/build/_env.bat` and `tools/build/setup_sdk.ps1`. `documentation/archive/dev-readme.md` and `current-status.md` also describe the SDK as built by hand from source; documentation/bootstrap.md pins `bd9b5191`.
4. `documentation/archive/current-status.md` and `README.md` present the colour grade as a live feature; `documentation/bootstrap.md` says it is a no-op in rebuilt runtimes because the SDK-side `present_grade_*` pass was not in the title patch (`shared/media/present_grade_compat.cpp` only defines the cvars; shader `shared/renderer/shaders/nhl_grade.comp`).
5. `documentation/archive/current-status.md` says "the high-cut path's ~3 fps" and "`E:\...\out\install\win-amd64`" was deleted; `documentation/archive/plume-exclusive-pivot-plan.md` (2026-06-22) proposes reversing the baseline. `documentation/archive/dev-readme.md` keeps the Vulkan baseline and `shared/app/nhllegacy_app.h` sets `NHL_VK_BACKEND=1` by default (unless `NHL_VK_BACKEND_OFF`), so the pivot is treated here as not adopted (inferred).
6. `README.md` links Releases at the upstream public repository; the private repo's releases flow through `documentation/launcher-and-release.md` (inferred; not verified).
7. `documentation/reference/nhl12-decomp-reference/nhl12_crash_debugging.md` references `tools\enable_nhl12_crash_dumps.ps1`; the repo has `tools/re/enable_crash_dumps.ps1`.
8. `documentation/archive/status-2026-11-29.md` itself records stale-code notes: a `sync_vote.cpp` comment says 0x83918BF1 (is 0x83D18BF1); the committed manifest holds a developer's local path (`nhllegacy_manifest.toml`).
9. `documentation/reference/nhl12-decomp-reference/` describes NHL 12 (`nhlzf.exe`), not the Legacy image; do not copy its guest addresses (they will not match the Legacy `default.xex`) (inferred from the README).
10. `documentation/archive/status-2026-11-29.md` header says "Updated 2026-11-06" but contains 2026-11-07 and 2026-11-12 entries; the date at the top lags the body.
11. `documentation/archive/current-status.md` and `documentation/archive/dev-readme.md` say `NHL_VK_RT_PATH` defaults to `fsi`. In `shared/app/nhllegacy_app.h` the default is now `fbo` (host render targets, with `execute_unclipped_draw_vs_on_cpu` on); `NHL_VK_RT_PATH=fsi` restores EDRAM emulation. The code comment cites 5.9 ms (fsi) vs 4.4 ms (fbo) GPU per frame in Play Now. Also `NHL_VK_BACKEND` is set to `1` automatically unless `NHL_VK_BACKEND_OFF` is set, so it no longer has to be passed.

## READMEs outside docs/

These are not under `docs/` but are the per-component entry docs; read them with the matching `documentation/` file.

| File | Covers (from location) | Covered by |
|---|---|---|
| `online/blazeserver/README.md` | Blaze server | `documentation/servers/blaze.md` |
| `online/zamboni/README.md`, `online/zamboni/ZamboniDedicated/README.md`, `online/zamboni/ZamboniSynth/README.md` | Zamboni server and its parts | `documentation/servers/zamboni.md` |
| `online/matchserver/README.md` | Match server | `documentation/servers/matchserver.md` |
| `launcher/README.md` | Rust launcher workspace | `documentation/launcher-and-release.md`, `documentation/workflows/deploy-and-operations.md` |
| `tools/deploy/README.md`, `tools/deploy/staging/README.md` | Deploy and staging | `documentation/workflows/deploy-and-operations.md` |
| `tools/vp6-converter/README.md` | VP6 movie converter | `documentation/tools/python-tools.md`, `documentation/game/frontend-and-assets.md` |
| `tools/release/README.payload.md` | README shipped in the release payload | `documentation/launcher-and-release.md` |
| `shared/assets/modern-teams/README.md` | Modern favourite-team assets | `documentation/game/frontend-and-assets.md` |

## Files not covered in detail

`documentation/archive/netcode-plan-detail.md`, `documentation/archive/agent-coordination-handoff.md`, `documentation/reference/nhl12-decomp-reference/nhl12_renderer_system_notes.md` and the `highcut-*` prompts were classified from their headers and banners, not read end to end. `digest-2a.txt` and `digest-2b.txt` were not opened (the header of `facts.md` describes them).
