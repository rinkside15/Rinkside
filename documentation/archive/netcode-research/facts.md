# Server-hosted netcode for RinkSide: requirements and verified facts

Condensed from two research rounds (20 agents; every area adversarially verified). The full per-area digests are next to this folder: `..\digest-1a.txt` (checkpoint, drift, mid-match join), `..\digest-1b.txt` (slots, inputs, servers), `..\digest-2a.txt` (replay system, today's lag), `..\digest-2b.txt` (hosting, netcode survey). The raw results are `research-round1.json` and `research-round2.json` here. Guest addresses refer to the dumped game image; `sub_XXXXXXXX` is a guest function. Facts marked (unverified) or (estimate) are not settled.

## What the user wants

- Matches **hosted on a server** with netcode that is "extremely good and planned out thoughtfully".
- **All online modes matter**: Online Versus (ranked, unranked, Play a Friend; OSDK mode 1), HUT online (mode 6, peer hosted, no relay switch), Online Team Play (mode 3), EASHL Drop-In (mode 3 + ClubRules), EASHL Club (mode 5).
- **True in-game spectating**: a spectator's own game renders the live match with the engine (not video). Plus **live spectating on the website**.
- Accepted targets:
  - T1: feels like offline play up to about 100 ms ping;
  - T2: one player's lag never slows anyone else;
  - T3: spectators can join any time;
  - T4: no visible desync.
- Process: plan first. No code until the user approves a phased plan.

## Practical constraints

- This PC cannot build the game yet: LLVM, the Vulkan SDK and the ReXGlue SDK build plus codegen from the user's `default.xex` are needed (about 10-15 GB, 1-2 h, not approved yet). The C# servers, the Python match server and the website can be built and tested here.
- The production servers today (per repo docs) run Blaze + relay + match server on a small ARM64 VM. Game copies need x86-64-v3, or a native ARM64 port whose cross-CPU determinism is unproven. The user also has access to a second server (CPU type unknown).
- Players run Windows, or Linux through Proton/Wine.
- A server copy of the game needs game files from the operator's own disc image (about 10 GB, shared read-only per host).
- There is a one-PC test rig (`scripts/e2e/online_local.ps1` runs up to 4 copies) and a scripted controller (`NHL_DEV_PAD`).

## How online play works today (verified)

1. **Lockstep over DirtySDK NetGameDist.**
   - Gameplay runs on the "NHL Sim Thread" at a fixed 60 Hz step, separate from rendering.
   - Online, it advances 2 sim frames per merged network record. A record is built only when every present slot has an input queued (merge sub_8313EA38).
   - It runs up to 10 sim frames per pass, back to back, with no wall-clock gate, so fast-forward works.
   - Each copy builds one 0xFC-byte PlayerInput about every 32 ms. The input has a 12-bit position mask (which skaters it drives), per-slot flag words and pad states, and is delta-encoded against the previous one.
   - Inputs carrying sync records (about every 5th in play) are sent Guaranteed; the rest are Supersedable.
2. **Team modes (OSDK 3/5/7/8/9/10) use the multi comm against the C# relay** (`tools/zamboni/ZamboniDedicated`).
   - The relay ticks at 30 Hz on a Stopwatch. Per recipient it sends CombinedInputs: the other players' entries plus the recipient's own consumed count.
   - After a start gate, Empty means "repeat that player's last input". Disconnected means a deterministic drop.
   - The relay never waits; a late input is applied on a later tick.
   - Catch-up ticks (commit ba18e4c) make every copy run up to 2x while one player's backlog drains.
   - The relay stops ticking after 4 consecutive ticks with no input from anyone.
   - With 9-12 players, clients send on a fixed 66 ms timer.
3. **Versus and HUT use the 2-player comm, peer hosted** through the match server's UDP tunnel (encrypted ProtoTunnel stream, opaque to the server).
   - Symmetric lockstep: Empty is dropped, and the merge waits.
   - Either player's late input, loss or low frame rate freezes both screens. A PC rendering under about 31 fps slows the match.
   - A `VersusOnGameServer` switch puts mode 1 (not HUT) on the relay. Players preferred peer hosting, but that relay trial was confounded by a bug fixed 10 s after the revert (inputs arriving ~2 s late, ba18e4c). The preference is weak evidence.
4. **Input latency today (no prediction anywhere).**
   - Relay own input: about RTT to the relay + 0-33 ms tick wait.
   - Peer: about one-way A -> tunnel -> B.
   - Both add input sampling (about 32 ms) and the game's adaptive render lag of 0.25-3.5 frames (see 10).
   - No press-to-effect, ping or desync numbers have ever been measured.
5. **Loss.** The game's link is reliable, in order, go-back-N. One lost packet stalls that copy's input delivery for at least a resend round trip (relay timers 150-300 ms). The relay duplicates packets only for 5 s after a resend.
6. **Clock.** Nothing synchronizes a client's 32 ms input clock with the relay's 33.33 ms tick. A stalled client bursts its backlog (up to about 61 inputs). The protocol gives a server no way to steer a client's clock today. Game speed equals tick cadence.
7. **Desync check.**
   - Every 10 frames of play a coarse sync value is recorded: the puck's x+y+z float bits, plus floor(x)+floor(z) of 40 objects, plus a short. It misses small differences until they cross a floor() boundary.
   - The checker is QueueManager+0xD74, the lowest present slot. The local slot byte is 0x83D18BF1 (the repo comment's 0x83918BF1 is a typo).
   - With 2 players any mismatch sets flag 8, and every copy restores its OWN LastMilestone at a forced faceoff, with no input replay. The 5th desync disconnects everyone.
   - With 3+ players RinkSide disabled the rewind; the relay's SyncVote drops a copy that has been out of step for 60 s.
8. **Drift.**
   - Team Play/EASHL copies drift 2-15 s into play on clean connections, often 2-3 copies sharing a wrong state. The cause is unknown.
   - Two copies on one PC: 0 of 600 records differed, even after 2.5 s stalls with fast-forward catch-up.
   - Candidates:
     - vlogefp128 (63 sites, including gameplay animation and move code) is compiled to the host UCRT `log2f`. It is misrounded on 0.12% of inputs, and differs under Wine/Proton and between FMA3/non-FMA3 CRT paths. Cross-platform drift is plausible but unconfirmed.
     - Unlike or uncapped frame rates (RinkSide defaults to uncapped; online correctness at high fps is unvalidated).
     - GPU-to-CPU channels: occlusion query counts, readback contents and memexport, if any feed sim state (unknown).
     - Allocation or timing order.
   - The shipped build (`-march=x86-64-v3`, vk-opt/pgo) has never been rig-verified for in-step play.
   - Desync trace tooling exists (POST /api/desync, `tools/analysis/desync_compare.py`), but no finding is recorded yet.
9. **Milestones (the game's own checkpoint).**
   - MilestoneManager is at *(0x83C1E89C)+0x174. A milestone is an untagged, field-serialized blob of about 20 KB in a 22,000-byte buffer.
   - It holds the tick, the gameplay RNG seed, the game clock, period, stats, SITCOM flow state, team AI and per-player AI scalars. Four pointer kinds are written as indices.
   - It does NOT hold positions, velocities or animation.
   - It is taken once per stoppage, patched in place during the stoppage (line changes, fatigue) and restored on EVERY faceoff enter, in all modes.
   - A faceoff is entered through the SYNCHING barrier (every active slot's flag 0x10 in the input stream), on the same tick on all copies.
   - Cross-copy restore is plausible but unverified: the receiver needs the same object set and order, and raw blocks could hold pointers. It can only correct drift at faceoffs.
10. **Replay / render path.**
    - All live gameplay is drawn from the replay module (*0x83C31E9C). Each 30 Hz sim tick records a compact render-state frame into a 22 MB ReplayBuf:
      - bone poses: 14 B per bone x 106 bones per on-ice biped;
      - 44 per-biped records of 60 B, with no pointers;
      - 704 B of puck sub-samples;
      - camera, nets, props and effects;
      - a 4 KB sound-event block;
      - crowd, bench and face sections that hold raw guest pointers.
    - The renderer interpolates these frames, behind a built-in lag controller (SetLagParams; the online code adapts it from jitter).
    - Frames are display-only: they hold no simulation state.
    - Live-replay spectating is engine-native and needs no determinism. It needs:
      - about 3-8 Mbit/s per spectator (estimate, unmeasured);
      - an identical match setup;
      - pointer remapping, or disabling, of the bench/crowd/face sections;
      - a side channel for HUD, commentary and cut-scenes (stoppages are not recorded);
      - keyframe-aware or reliable delivery (8-frame delta buckets).
11. **Spectator/observer support.**
    - None in the client's Blaze (SLOT_PUBLIC/SLOT_PRIVATE only).
    - sub_83147D98 drops every member whose name starts with '@' from all native online setup lists. This may allow a hidden member (untested).
    - Hard 12-member caps exist in the native lists, the QueueManager and the tick record.
    - A receive-only copy needs patches: a free dist index with its own roster bit, or a host-side feeder into the QueueManager. It must never be the checker and must keep a zero position mask (overlapping masks hang the merge).
    - Versus needs the feeder route.
    - Pre-match lobby messages (sides, positions, lineups) are forwarded live and never stored. Relay LobbyMessage fragments from different senders can interleave.
12. **Mid-match join.**
    - Emulator save-states are impossible: recompiled threads run on host stacks.
    - Option A: replay a recorded input log from Ready at up to about 10x speed. This is CPU-bound and unmeasured, and must be ack-paced (no more than about 600 records ahead).
    - Option B: the milestone at the next faceoff plus the inputs since.
    - Both need determinism, or a correction channel.
13. **A headless server copy is feasible with work.**
    - Needed:
      - a null GPU backend (Xenia's null command processor is about 58 lines, but the SDK also needs provider/presenter-less setup);
      - an audio change (SDL dummy is compiled out: rebuild, or write a null driver);
      - no window (custom host, or a hidden window / Xvfb under Wine);
      - dropping the FidelityFX/Vulkan import for server builds;
      - an observer role, because a server copy cannot be a 13th member.
    - Cost estimate (unmeasured): 0.5-1.5 cores and about 1 GB RAM per match, so 10-30 matches per 16-core x86 box, about 100x the relay's cost.
    - A server copy only helps if it stays in step, or is made the authority that pushes corrections.
14. **Server facts.**
    - Blaze JoinGameAsync has no game-state check. RemovePlayer, AdvanceGameState, SetGameSettings, UpdateGameSession and UpdateMeshConnection check no authorization (security bugs).
    - Any member's game report is trusted.
    - Ranked forfeits are keyed on ServerPlayers.Count == 2, and head-to-head end rules on _maxClients == 2 / mMaxPlayerCapacity <= 2.
    - The relay sends synchronously on its tick thread, so spectator fan-out should live elsewhere.
15. **State of the art (survey, sourced).**
    - Rocket League: a 120 Hz server-authoritative simulation; the client predicts everything; the server buffers inputs and never waits; corrections roll back all physics and re-simulate.
    - GGPO and Photon Quantum: deterministic rollback with save/load every frame, prediction of at most about 8 frames, about 3 frames of input delay. In Quantum the server is the clock and input authority, and late join uses a server-side snapshot.
    - Retrofitting rollback is expensive: Mortal Kombat spent about 2 man-years on serialization and about 8 in total.
    - Quality norms:
      - at most about 50 ms of added delay;
      - a rollback window of at most 6-8 frames at 60 Hz, with latency beyond that turned into input delay;
      - server placement for at most 35-50 ms RTT;
      - small adaptive buffers with time dilation;
      - always-on redundancy against loss.
    - Spectators: buffered and delayed (SourceTV); the Overwatch kill cam replays network data in a second world.

## Open questions that decide the design (runtime experiments)

- **Root cause of drift.** Run a deterministic log2f, frame-rate parity, the GPU channels, and desync-trace comparisons.
- **Cross-copy milestone load.** Restore copy A's milestone in copy B at a faceoff.
- **Per-tick sim CPU cost.** Sets catch-up speed, rollback affordability and server density.
- **Per-tick full sim-state capture/restore.** Needed for rollback. For example, dirty-page tracking of the guest heap written by the sim thread at the quiescent tick boundary. Find its size and the cost of capture and restore. Side effects (audio, VFX, camera) during re-simulation.
- **Replay-frame stream.** Measured size and rate; injecting frames into another copy.
- **'@' hidden member and the receive-only feeder.**
- **A null-GPU server copy** staying in step with real clients.
