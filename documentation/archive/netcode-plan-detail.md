# RinkSide netcode plan: engineering detail (draft for approval)

This is a design only. No code is written until the user approves it. A number marked "estimate", or tied to an experiment ID (R, D, A, F, L, S, V, B), is unverified until that experiment runs. Section 8.1 defines every ID.

The short version for decisions is `documentation/archive/netcode-plan.md`. The research behind both is in `documentation/archive/netcode-research/`: `facts.md` holds requirements and verified facts, and `digest-*.txt` the verified research rounds. `digest-3.txt` is the simulation map. Addresses are guest addresses from static reading of the game image; re-check any single one before building on it.

## 1. Summary

RinkSide keeps the game's own netcode model, where every copy of the game simulates the match from one shared stream of inputs, and runs every part of that model on servers. One relay per match owns the clock. It ticks 30 times a second, never waits for anyone, fills a late input with "repeat that player's last input", and records every tick. Next to each relay runs a **referee**: a headless copy of the game that plays the same stream. The referee decides results, feeds the website and spectators, and hands every player's game its checkpoint at every faceoff, so a desync cannot outlast the next whistle.

The first game release removes today's freezes and fast-forwards in every mode and moves Versus and HUT onto the relay. Offline-like controls at 100 ms ping need prediction with rollback, and this engine may not allow it. The plan tests that first, in a time-boxed probe, and builds it for Versus and HUT only if the probe passes. Spectators watch in their own game, rendered by the engine, and can join at any time.

### Target scorecard

| Target | Honest status | Phase | Rests on |
|---|---|---|---|
| **T1** Feels like offline play up to ~100 ms ping | **Not met by lockstep.** After Phase 2 an input costs about RTT + 31-41 ms over offline, so a 50 ms budget is met only up to ~10-20 ms RTT. **Met after gate** for Versus and HUT if rollback passes Gate G1: own input about 10 ms over offline up to ~100 ms RTT on a clean line (tier A; ~43 ms at 100 ms on a jittery line). One judge put the odds of passing below even. Team modes come later and are less likely. | 2 (lockstep), 5 (Versus/HUT), 7a (team modes) | R1-R9, D11, B1. L2 may show hockey tolerates more than 50 ms. |
| **T2** One player's lag never slows anyone else | **Met in live play after Phase 2** in every mode. **Bounded, not strict, at match start and stoppages**: once the bounds ship (Phase 2 or 4), a late copy can hold a faceoff for up to 3 s (team modes) or 15 s (Versus/HUT), and the start for up to 60 s. | 0, 2 | L3-L8, L10, V1 |
| **T3** Spectators can join any time | **Website**: live scoreboard and timeline in Phase 0; a 2D rink from the referee in Phase 4. That meets "live spectating on the website" only by interpretation until you choose its form (decision 10). **In-game**: met after gate in Phase 6, for refereed matches. | 0, 4, 6 | A1-A3, A8, F5, S1-S4 |
| **T4** No visible desync | **Results and live data: met in Phase 4** (refereed matches). **On screen: drift is capped at one whistle-to-whistle stretch** from Phase 4 (gates F1-F4). Determinism fixes make it rarer, but the drift cause is unknown. Removing mid-play drift needs Phase 7b, which is conditional and gated. Unrefereed matches behave as today. | 2, 4, 7b | D1-D11, A4-A5, A8, F1-F6, S2 |

Money and effort are low-confidence estimates: monthly hosting cost in section 7.2, effort per phase in section 8.2. Phases 0-4 and 6 come to about 13-21 developer-months; that is everything except the rollback build (Phase 5) and the conditional extensions (Phase 7). One judge's estimate for the comparable source designs, excluding rollback, was 9-24.

### Changes after the simulation map (2026-11-04)

A later static pass mapped the match simulation itself (`digest-3.txt`). These changes follow from it:

- **The referee is the "match server copy", and it runs all gameplay.** A physics-only server is not possible. The puck engine (EA's own; no Havok, PhysX or Bullet) collides with 44 biped proxies (36 skaters, 4 goalies, the referee, a thespian and 2 coaches) posed from ANT animation bones every tick, and checking and ragdoll are ANT scene ops. Every gameplay tick runs AiModule0, AiModule1 (the ANT SceneOpMatrix with ITK and rwphysics) and PhysicsModule, at a fixed dt of 1/30 s (0x820C8AC4). The alternate 60 Hz frame (presentation and replay recording), rendering and audio could be dropped only by emulating their effects on the sim:
  - the render scene-switch arm, without which no match starts;
  - the ScriptsManager's writes to the requested sub-state, and its wall-clock timing, which gates PRE_FACEOFF and STORYTELLER.

  Whether audio and the crowd feed anything back is unverified. That is the conditional 7f, not the first build. A 120 Hz step like Rocket League's would mean changing that constant and the module periods, so it is out of scope.
- **Input feed.** The game takes all pad input from one queue on NHLInputSystem (*0x83D18BE8), and swaps that queue itself between offline and online (sub_8360E098). The queue's count alone decides how many sim frames run. So the referee, spectators and the rollback feeder can be fed merged 0xFC records directly, with the comm bypassed (R8). The referee then never waits on the network (section 2.7). Not every input is in the pad record: strategy and lineup commands arrive as UI natives and GameInterfaceMsg (online, through game+0xAC), and controller settings (scheme, ControllerSettings flags, NHLController setting bytes) are read live. A comm-bypassing feeder must carry and order these as well.
- **Rollback capture.** Sim objects live in heaps shared with every other subsystem. They are also allocated and freed during live play: per-player AI state at every line change, and ANT runtime objects through a separate allocator wrapper. In hockey, line changes happen on the fly, so treating those ticks as barrier ticks would stall prediction many times a period. A dedicated simulation memory arena (R9) becomes the preferred capture route (section 2.8).
- **Job threads.** By default, ANT/ITK/ragdoll evaluation and per-skater SceneOpMatrix setup run on EA::Jobs workers. That is the top-ranked determinism hazard. Three of the game's own tunables inline the main worker stages, but other jobs near the tick are not covered by them. D11 must list every job that runs during a tick and show that each is inlined or order-independent (section 4.1).
- **Camera gating.** Human input is skipped on any tick where NHLCameras vfn 0x280 is true. A copy with no local player (referee, spectator) must give the same answer as players' copies (A8).
- **Faceoff reseed.** Every milestone restore re-draws the gameplay seed from the main RNG (D10, C1).

### Phase 1 results and decisions so far (2026-11-04)

All on one PC (i7-8700K, the Mid class), each re-checked from raw data by a separate reviewer. Notes and data are in `D:\rinkside-wt\exp\results\e1`-`e3`; `documentation/archive/status-2026-11-29.md` has the summary.

- **R3, CPU per tick (E1).** On the optimized build (-O3, x86-64-v3, ThinLTO, no PGO), CPU-vs-CPU Play Now, live play only, c is:
  - about 9.5 ms with jobs on worker threads;
  - about 14.5 ms with `NHL_DET_SYNCJOBS`;
  - about 14.9 ms with every determinism switch.

  Stoppage ticks are much cheaper (A 0.6-5 ms) and must be filtered out. The sim thread is 87-94% on-CPU. Gate G1's CPU part therefore fails both tier A (c ≤ 3.4 ms) and tier B (c ≤ 6.0 ms) on Mid today; W=1 is marginal (about 19-20.5 ms of the 20 ms budget).
- **Decision (the user, 2026-11-04).** Keep prediction. Do not take the tier C fallback for speed reasons; make the sim faster instead. Phase 1's prediction track gains a performance sub-track. It profiles the live-play tick and tests these levers in turn:
  - the recompiler's register-as-local codegen options, all off today, so every guest register lives in the context struct in memory;
  - PGO, which release builds use and E1 did not;
  - core pinning;
  - skipping presentation and audio work in re-simulated ticks;
  - more job parallelism;
  - bit-exact native rewrites of hot functions.

  Every speed change must keep copies bit-identical; a mixed-build two-copy match with probe digests is the check.
- **D11 and drift (E2).** Two copies of one build on one PC stayed bit-identical through about 3.2 minutes of Online Team Play: puck, 40 bodies, clock, period, seed and GameStats, on every tick. That held with jobs threaded and with every switch on. The reported 2-15 s drift is therefore a cross-machine effect (CRT or FMA math paths, Proton, drivers or network timing), and needs a second PC to reproduce.
  - The same run found a guest heap pointer that differs between the two copies (GameStats team block +0x74C). Heap addresses are not stable across copies, which is evidence against F6 and against moving heap state between copies without the arena (R9).
- **L5 (E3).** With `NHL_VERSUS_REPEAT=1`, a 4 s uplink hold on one Versus player left the other playing at 59+ frames/s, and both stayed identical. Without the switch, both froze.
  - Open: holds of 1 s are resolved only to about 1 s.
  - Defect: after a 4 s hold, the held player sends no inputs for 6-8 s, starting about 11 s later.
- **Sync check.** The game's own sync check logged nothing in any 2-copy online run. Either it never compares in these modes or our hook never fires. Section 4.2 cannot rely on it until that is explained.

### How this plan was assembled

- **Base:** the "staged" design (relay first, a server-only first phase, every risky step behind an experiment). All three judges picked it. Totals: staged 161, authority 151, feel 150.
- **Grafted from "authority":**
  - the referee as a core component and the sole judge;
  - faceoff resync and the correct barrier rule;
  - pointer-free group hashes;
  - rollout flags, security items, and region choice by the worst player's RTT.
- **Grafted from "feel":**
  - the rollback prove-or-kill probe, moved into the first probe build;
  - its rollback design, with the judges' fixes;
  - the precise tick timer;
  - the exe hash per match, the latency probe chain and relay mask validation.

| Judges' fatal finding | Fix in this plan |
|---|---|
| Rollback probed last (staged, authority) | Phase 1, before any rollback build, time-boxed (section 10). |
| Rollback CPU budget assumed few mispredictions | Sized for a misprediction on nearly every tick (analog sticks). W=4 needs c ≤ ~3.4 ms per tick (section 2.8). R7 measures the rate. |
| Page-granular undo reverts other threads' writes; SDK cannot track XEX or virtual heaps | R1 maps pages shared with other threads, down to bytes. Shared pages need a codegen store log or a preserve mask, or G1 fails. SDK limits checked in `xmemory.cpp`: access-violation callbacks are physical-heap only, and the 0x80000000 and 0x90000000 views alias. |
| Whole re-simulation behind a render lockout | Render is locked only during the restore. Re-recorded frames go in under the replay lock (R6). |
| Transport rewrite before the rollback gate (feel) | No rewrite. The stock relay stream already gives final, edge-preserving substitution (section 2.5). A new channel is built only on a measured trigger. |
| Server injects 0x10 for a late player (feel) | Never. A late player is bounded and then dropped through a stream entry. Slotless copies force the state at the exit record (section 3.2). |
| 3 s barrier drop forfeits Versus/HUT (authority) | Versus/HUT get a 15 s bound. What follows it is decision 7, and HUT, which has no leaver rule today, is decision 9. |
| Majority healing; no 2-player arbiter (staged) | The referee is the only judge. No majority votes. |
| Latency model ignored the receive pump and online display lag (authority, feel) | The staged model is used, including P and L (section 3.1). |
| Player-visible fixes waited for the referee (authority) | Phase 2 does not depend on the referee. |
| Fast-forward resync on the drifted PC (feel) | Dropped: it reproduces systematic drift. |
| Hashes include per-copy pointers | Hashes cover only pointer-free byte ranges taken from desync traces (D2). |
| Catch-up ticks, mask griefing, bit-8 griefing left open (staged) | Catch-up ticks removed for steered matches. Relay validates masks and flags. Clients resolve overlaps deterministically. Bit 8 is honoured only from the checker. |

**Where the judges disagreed:**

1. **Referee scope** (every match, or only where results count). *Decision:* required for every match whose result changes a rating, season or club record, and for every predicted match; best-effort for all other matches within the budget. *Why:* a referee costs about 100x a relay per match, and trust matters most where results count.
2. **Majority milestone healing without a referee.** *Decision:* not built. *Why:* a majority does not exist with 2 players and is wrong when copies share a platform error. One correction path is less to build and test.
3. **Barrier bound** (3 s drop, per-mode bound, or client tick-count timeout). *Decision:* the server times it and executes it as a stream entry. Team modes drop at 3 s; Versus/HUT wait 15 s, then decision 7 (Versus) or 9 (HUT) applies. *Why:* a server timer applied through the stream is stream-wide by construction, and 15 s keeps a faceoff hitch from becoming a ranked forfeit.
4. **Prediction transport** (new absolute-input UDP protocol, or the stock stream). *Decision:* keep the stock stream, plus steering, duplicates or bundling, and a precise tick. Build the new protocol only if Phase 5 measurements show confirmed ticks arriving later than the prediction window. *Why:* Empty = repeat plus the consumed count already make substitution final for every copy, the late player's included. A late input is applied on a later tick rather than replaced by a substitute, so a press inside a late tick is not lost. (A pending Supersedable input can still fold into a newer one, as today; steering keeps the backlog at one input, so that is rare.) The rewrite would buy burst-loss tolerance and tick-stamped inputs. Tick stamps would end the input shifts a late input causes today (section 2.4). Shift repair removes most of those shifts, and the Phase 5 trigger counts the rest.
5. **Website rink in unrefereed matches** (player upload marked unverified, or referee only). *Decision:* referee only. Unrefereed matches keep the scoreboard. *Why:* avoids a second data path that a modified client could forge.
6. **Containment with referee frames** (core, or conditional). *Decision:* conditional (7b), triggered by measured residual drift. *Why:* if determinism fixes and faceoff resync make drift rare, frame injection is not worth its reverse-engineering surface.
7. **When rollback ships relative to the referee.** *Decision:* it can be built and piloted with friends alongside Phases 3-4. Every pilot match has at least a shadow referee, and matches that drifted are left out of B1. General rollout waits for Phase 4. A predicted match always has a referee; with none free, it runs lockstep. *Why:* prediction must switch off the game's own 2-player check (its sync records would be computed on guesses), so the referee is the only judge left.
8. **Roster-order and lobby-fragment fixes** (fix now, or on evidence). *Decision:* fix lobby fragments now and roster order on evidence. Fragments carry no sender or offset, and the relay forwards them as they arrive (verified). The server-only fix is to forward each sender's multi-fragment message as one unit. Roster order is logged in Phase 0 (D3) and fixed if it differs. *Why:* the fragment mechanism is verified, and the referee and spectators are built from the same log.

### Assumptions made (unattended run)

1. FACTS.md states the user's current targets and constraints.
2. Volunteers can lend at least one Linux/Proton PC and one AMD PC for Phase 1.
3. Ranked Team Play exists (the side-select script sets position locks for it). It is treated like ranked Versus for referee requirements.
4. Until L2 measures it, hockey's tolerance for added delay is the 50 ms literature norm.
5. Peak concurrent matches are unknown. Phase 0 telemetry measures them before any hosting purchase.
6. Host prices come from the author's knowledge of provider price lists up to mid-2026. They were not re-checked, because this run had no network access. Check them again before buying.
7. Effort figures assume one experienced developer working full time. Rollout weeks add calendar time.
8. "CPU class" means one of three classes. **Low:** 4-core x86-64-v3 CPUs, such as a Core i5-4590 or i5-6500 (2014-2016), or a Steam Deck. **Mid:** 6-core CPUs from 2019-2021, such as a Ryzen 5 3600 or Core i5-10400. **High:** 8 or more cores from 2022 on, such as a Ryzen 7 7700 or Core i7-12700. "Reference PCs" and "mid-range" mean Mid; "minimum-spec" means Low.

## 2. How it works

In plain terms: a server keeps time and decides the order of everyone's button presses. Every player's game plays the match from that one stream. A server-side copy of the game plays it too, and acts as the referee. Players' games are checked against the referee. At every faceoff they load the referee's checkpoint, so they cannot stay wrong.

### 2.1 Who decides what

| Concern | Decided by | Notes |
|---|---|---|
| Tick clock: 30.000 ticks/s; 1 tick = 1 merged record = 2 sim frames at 60 Hz | Relay | Game speed equals tick cadence (verified), so this clock must be steady. |
| Which input each player has on each tick | Relay | A late input becomes Empty = "repeat last input" on every copy. That includes the late player's own copy, through the consumed count (verified). The late input then applies on a later tick. Only a newer Supersedable input can replace a pending one, as today. |
| Game state, results, live data (refereed matches) | Referee copy | Clients are checked against it and loaded from it at faceoffs. Client reports become cross-checks. |
| Game state (unrefereed matches) | Every copy, with today's checks | 2-player rewind and the 3+ player vote, as today. |
| Membership, slots, spectators, region | Blaze | With the security fences in section 7. |
| What a player sees | That player's own copy (lockstep or predicted) | Corrected toward the referee at faceoffs. |
| What a spectator sees | The spectator's own copy of the delayed stream | Checked against the referee. |

### 2.2 Components

```
  players' PCs                    regional game host (x86-64-v3)                   central VM (ARM64)
 +--------------+   inputs    +--------------------------------------+  setup,   +----------------+
 | game copy A  |------------>| relay, one per match                 |  slots    | Blaze          |
 | sim 60 Hz    |<------------|   30 Hz clock, input order, tick log |<--------->+----------------+
 +--------------+   ticks     |   authority service                  |           +----------------+
 +--------------+ (dup/bundle)|--------------------------------------|  results, | match server   |--> website
 | game copy B  |<----------->| referee copy (headless, observer)    |---------->|  telemetry,    |    (SSE)
 +--------------+  authority  |   digests, milestones, results       |  live     |  live feed     |
                   channel    |--------------------------------------|  data     +----------------+
                   (MAC)      | spectator relay (own threads)        |
                              +--------------------------------------+
                                     | delayed log + referee data (TCP)
                                     v
                              spectators' PCs: same game in observer mode
```

| Component | Where | Role | Change |
|---|---|---|---|
| Blaze (C#) | Central | Sign-in, matchmaking, slots, topology per mode, region per match, observer collection, result intake | Security fences (Phase 0); Versus/HUT topology and the relay-failure void rule (2); observers (3); referee results (4); spectators (6) |
| Match server (Python) | Central | Accounts, tickets, release gate, tunnel, `/api/live`, desync traces, website | Telemetry intake (0); netcode version (2); referee live feed and SSE (4) |
| Relay (ZamboniDedicated) | In the Blaze process today; regional hosts from Phase 3 | One instance per match: tick, inputs, Empty fill, tick log | Telemetry, duplicates, precise tick (0); steering, validation, no catch-up (2); referee pipe, heartbeat (3); authority service (4) |
| Referee copy | Same host as its relay, or a central x86 host (split placement, section 7.1) | The client release in server mode, as an observer | New (3); judge (4) |
| Spectator relay | One per host, own threads | Delayed fan-out of logs and referee data | New (6) |
| Game client | Players and spectators | Lockstep copy; predicted copy (if G1 passes); observer mode | From Phase 2 |

### 2.3 Two client paths, one stream

- **Lockstep path** (every mode, from Phase 2). A copy advances only when relay ticks arrive. Its own input takes effect after a round trip. This is today's model, plus send steering, loss redundancy and no catch-up ticks.
- **Predicted path** (Versus/HUT from Phase 5; team modes later; only if G1 passes). A copy runs ahead on a local clock and applies its own input at once. It guesses other players' inputs ("repeat last") and rolls back when the relay's confirmed tick differs. The wire format and relay stream are the same as the lockstep path.

### 2.4 Clocks

- **Relay tick.** 30.000 Hz on a high-resolution waitable timer with a short spin tail. Today it uses a Stopwatch with `Thread.Sleep(1)`, adds the period to the deadline, and so runs late ticks back to back. After a stall of its own, the new relay re-anchors the deadline and never runs late ticks back to back. Catch-up ticks are removed for steered matches (Phase 2). The rule "send nothing after 4 ticks with no input from anyone" stays, and gaps are logged.
- **Client send clock** (Phase 2, L7). Steering controls the phase and rate of the inputs the game decides to send. It never creates inputs. In stoppages, intermissions and 9-12 player lobbies (66 ms timer) the game sends fewer inputs than one per tick, and the relay's 4-empty-tick pause must still fire. Each input is phase-locked to reach the relay a margin m before its tick:
  - m starts at 5 ms and is set from the measured late rate;
  - the clock shifts at most 1 ms per input, and the rate within ±2%;
  - after a stall the client skips missed slots instead of bursting.
- **Shift repair** (part of steering). The relay applies each player's next queued input, with no tick stamp (verified). So one late input delays all of that player's later inputs by a tick until the queue shrinks. In Versus and HUT every input is Guaranteed, so the relay can never fold a backlog. The client detects a shift from the consumed counts: a tick with consumed = 0, then an estimated backlog of 2 or more for 2-3 ticks. While the backlog is above 1, it skips one send slot per tick and folds the skipped pad state (press edges included) into the next input. L7 must show that no press is lost.

  The client estimates its wait and backlog from its own send times and the consumed counts. A relay slack report on the authority channel is added only if L7 shows that estimate is too noisy.
- **Sim clock.** On the lockstep path, paced by arriving records, as today. On the predicted path, a local clock steered to the relay by ±3% time dilation (±10% when far off), re-anchored beyond 3 ticks of error.
- **Display lag** (the replay playback lag that SetLagParams sets). On the lockstep path it is computed from each copy's own tick arrivals, if L8 confirms that today everyone follows the checker's jitter. On the predicted path it is pinned to the offline values.
- **Referee.** It simulates each tick as soon as the relay hands it over, so it runs ahead of every client by about the downlink delay. Data the referee creates at a barrier exit leaves only a few milliseconds before clients process the same exit, which is too little to deliver it. So faceoff data is sent earlier (section 4.3, C1). Everything is keyed by the **stream index** (merged records since Ready): digests, milestones, joins and frames. Game time and the faceoff ordinal ride along as fields. Game time is not a key, because it stops in stoppages and is written back at every faceoff restore.
- **Spectators.** They play the log D seconds behind live, faster while catching up. The server enforces D.

### 2.5 Transports

| Path | Transport | Notes |
|---|---|---|
| Inputs and ticks | The game's NetGameDist over the relay's UDP port; wire format unchanged | Downlink: each packet sent again with the next one (today's 5-second mode made permanent, Phase 0, after L3). Bundling of earlier ticks only if L3 shows the game accepts it. Resend timers set from measured RTT. Uplink: the game already bundles unacknowledged inputs (L3 confirms under loss). |
| Authority channel (Phase 4) | RinkSide-owned UDP from host code, to the relay port, marked by a 4-byte magic | **Per-client keys.** The match server gives each client a secret with its game ticket, over HTTPS. The per-match key is HMAC(secret, match UUID), and the authority service gets it server to server. No other participant can compute it, and it is never derived from Blaze session keys (a fixed prefix plus the account id, verified). Every message carries a MAC for its one recipient and a sequence number in a per-direction window. A client accepts authority datagrams only from the relay endpoint it plays through. Small messages repeat in the next packets; milestones are chunked with selective acks. Carries digests, milestone hashes and bytes, restore acks, slack reports and frames. |
| Referee pipe | Reliable and in order: loopback TCP or a named pipe; TCP between hosts under split placement | Never blocks the relay's tick thread. |
| Spectators | TCP from the spectator relay | Delayed, so resends are absorbed. |
| Website | Server-Sent Events from the match server | Referee data arrives server to server under the server key. |
| Peer tunnel | As today | Fallback for Versus/HUT until retired; keeps carrying friends and invites. |

**Why no new player protocol.** The judges asked the prediction path to have four properties. The stock stream already has, or can be given, each of them:

- **Final substitution.** Empty = repeat, and the consumed count tells the late player's own copy to repeat as well.
- **Edges preserved.** Late inputs are applied later, not replaced by a substitute. Only Supersedable folding, kept rare by steering, merges inputs.
- **Redundancy.** Duplicates or bundling.
- **Clock control.** Steering, with shift repair.

A new unreliable, absolute-input protocol with K-fold redundancy, tick-stamped inputs and own-slot confirmed entries is built only on the Phase 5 trigger. It would also allow a "neutral" substitute after 250 ms of outage, which the stock stream cannot express.

### 2.6 Data flows

1. **Match setup.** Blaze reserves a relay, plus a referee when the match is refereed. The relay logs every LobbyMessage (with sender slot and order), RosterUpdate, Readiness and the Ready point, and forwards them to the referee.
2. **Each tick.** The relay builds the slot-to-entry set and sends each player its CombinedInputs. It appends the set to the tick log and writes it to the referee pipe. The referee's feeder posts every slot's entry into its QueueManager. Each copy merges and runs 2 sim frames.
3. **Each tick, refereed matches (Phase 4).** Every copy computes a digest of the confirmed tick. Clients send theirs in batches over the authority channel, and the authority service compares them with the referee's.
4. **Each stoppage (Phase 4).** The referee sends its milestone hash, then the bytes, as early as F1 allows (C1). A copy whose own milestone matches the hash keeps its own. Only a mismatching copy loads the referee's bytes. Every copy acknowledges with a hash.
5. **Live data (Phase 4).** The referee's scoreboard, events and positions go to the match server and the spectator relay.
6. **Match end.** In refereed matches the referee's final state is the result. Client reports are cross-checks. If the clients agree with each other but not with the referee, the fault points at the referee alone (for example a null-GPU channel, A4). The result is then held for review and an alert is raised. Result posts are retried and idempotent (section 7.6).

### 2.7 The referee copy

- **One binary.** The referee is the client release started with a server-mode switch:
  - a null GPU backend (acknowledges fences, interrupts and register waits; needs no provider or presenter);
  - a null audio driver consuming audio at real-time pace;
  - no window;
  - a render cap of 10-30 fps (A6 must show this is safe).

  The SDK has none of these today: SDL dummy audio is compiled out, and the headless path still creates a GPU device. That is real work, not configuration. Also, rexruntime.dll statically imports amd_fidelityfx_vk.dll, and through it vulkan-1.dll (verified). The client release therefore delay-loads that import, or referee hosts ship a Vulkan loader. Referee and client exes must be byte-identical, checked by hash.
- **What it runs.** All gameplay: AiModule0, AiModule1 (ANT animation with ITK and ragdoll) and PhysicsModule, on every gameplay tick. Server mode keeps the guest render thread running against the null GPU, for two reasons:
  - only the render module's scene switch (sub_83618C08) sets *0x83BFE9B0 = 3, which both match load (gate 14) and the sim trigger wait on;
  - boot spin-waits on four render-task acknowledgements.

  A stripped copy that drops render, presentation and audio work would have to emulate those signals. It would also need to drive the presentation scripts' wall clock from the tick, because ScriptsManager gates PRE_FACEOFF, and to reproduce front-end writes to the game sub-state. That copy is the conditional cost saving 7f, not the first build.

  Even the full referee has wall-clock readers on its sim path: the ScriptsManager timeline, sub_83482CC0's per-stage wall-time accumulation, and sub_833BAFE8's and sub_833DD4E0's timed flag work. A5 and S4 must therefore run the same log rebuild at CPU speed and at real time, and compare digests. If they differ, the referee drives the guest stopwatch from the tick in Phase 3, not in 7f.
- **Observer role, shared with spectators.**
  - It is an '@'-named member. sub_83147D98 drops '@' members from every native setup list, so this is static evidence only; A2 tests it.
  - Its local index game+0xA4 is preset, so setup does not fail into state 9. If the lobby has a free index below 12, the preset uses it. In a full 12-member lobby (EASHL Club is often full) it aliases the highest slot. Index 12 is never used, because the slot tables (SetLocalSlot, the per-slot input words) have 12 entries.
  - Its input build, ParallelSync posts, TurnChooser turns and lineup writes are suppressed. It never holds a QueueManager slot, and its position mask stays 0. Observer copies also disable the checker comparison (sub_831417E0) with its resync flag (sub_8313AFA8), and every own-flag write (0x8360D630, 0x8360E4D8). An aliased index could otherwise make the observer act as the checker, which changes sim state on that copy alone (sub_83562650), or write a player's flags. A2-12 tests this.
  - A host-side **feeder** posts every slot's entry with the mode's Empty rule and the QM+4 and QM+0x3C gates (A1, and A1-12 for full lobbies). The simpler route, if R8 passes, bypasses the comm. The feeder decodes each entry with the stock decoder, builds the merged 0xFC record, and pushes it into a queue installed with the game's own swap (sub_8360E098). The online queue class (byte3 = 2 frames per record) keeps frame counts identical to players' copies. On a drop, the feeder must reproduce exactly what players' copies do, not improve on it. The stock drop path writes lineup code -1 and releases neither the skater nor the slot, so that skater idles with zero input until the next milestone sync rebuilds the UIN slots. The cleanest way is to set the record's drop fields, so the online queue's own peek runs the same drop path. A plain CUpdateQueue would skip it. Strategy and lineup commands and controller-setting changes are not in the pad record, so the feeder also carries them in stream order. R8 checks the drop path and these commands against players' copies.
  - **Camera gating (A8).** UIN skips human input on any tick where NHLCameras vfn 0x280 is true (sub_8351C178). A copy with no local player, or with a broadcast camera, must give the same answer as players' copies. Otherwise its skaters ignore pads that drive everyone else's.
  - Its own NotifyGameSetup must reproduce every Blaze attribute the players' setup reads. That includes the gameplay seed ('gsmp' vfn 0x28, stored at 0x83C875B4), whose source, probably the Blaze shared seed, is unverified. A2 compares the observer's seed and attributes with the players'.
- **Barriers.** As a non-slot, it never holds a barrier. If a barrier-exit record arrives while it is elsewhere in the stoppage flow, host code forces the SITCOM state at that record and logs it; the target count is zero.
- **Joining.** It joins at match creation and follows the lobby, or is handed the final setup at match start (A3 decides).
- **Outputs:**
  - a digest every tick;
  - its milestone at every stoppage;
  - replay frames on request;
  - scoreboard, events, and puck and player positions;
  - the final result;
  - its own CPU time and lag.
- **Failure.** If it dies, play continues and authority pauses. A watchdog restarts it and rebuilds it from the tick log at CPU speed (A5, S4), and it takes over at the next faceoff. Failures of the relay, host or central services are covered in section 7.6.
- **The guarantee.** Authority needs the referee to agree with *itself* (A5), not with every PC. How well clients agree with it decides only how often they need correcting. For the referee to reflect what players saw, it must also agree with in-step clients on real GPUs (A4).

### 2.8 The prediction path (built only if Gate G1 passes)

**When it predicts.** Only in live play by default. A copy stops predicting at a predicted whistle and runs confirmed ticks only through the stoppage. Presentation readiness differs per copy, so stoppages may not re-simulate exactly (R2 checks). After the faceoff exit it regains its lead by time dilation of up to 10%, taking about 1-1.5 s for a 3-4 tick lead. If R2 shows stoppages re-simulate exactly, it predicts through them instead. B1 judges whether the ramp is noticeable at the faceoff draw.

**Tick boundary.** Exactly one merged record per sim pass on every copy (D8). The boundary between passes is then a tick boundary, with no tick-local stack frames live; captures close there. JobManager work started inside a tick is drained before the tick closes (R4).

**State capture.** Pre-images of everything the sim writes in a tick, in guest memory.

- Excluded: guest thread stacks and the 0x70000000-0x7FFFFFFF range that `src/netplay.cpp`'s hasher already skips; network and input-queue state (NetGameDist rings, QueueManager, OCUQ), which the feeder owns; host-side SDK state; GPU and audio buffers.
- The mechanism is chosen from R1 and R3:

| Mechanism | How | Limits |
|---|---|---|
| M: simulation arena (preferred, R9) | While a match is loaded, route the sim's allocations into one fixed guest region, with its allocator bookkeeping inside the region, reset at match load. A capture is then a copy of the arena plus the sim's static ranges. Allocations and frees inside the rollback window rewind with it. | There are several allocation paths: sub_82E53E80; the category allocator through ICoreAllocator adapters (sub_82714460, vtable 0x8239CA60), which cover the ANT runtime through wrapper 0x83AA20F8; and RenderWare hooks. Category alone does not separate sim from presentation: CrowdAnimManager is ANIM, ReplayBenchAnimObject lives inside every anim player, and sim containers are EASTL/FIXEDALLOC. R9 must find a rule, such as the allocating thread plus an open-tick flag, and prove it complete. The arena also makes captures byte-portable between copies with the same build and setup, provided outside pointees (ANT assets, tunables) sit at the same addresses (F6). |
| B: region copy | Copy the measured hot regions each tick (the probe's default) | Cost grows with region size: about 0.5-0.8 ms per 8 MB (estimate) |
| A: write-protect faults | First write to a page saves it | Needs the SDK's access-violation callback extended beyond the physical heap, with both aliased XEX views protected. Per-fault cost under Wine is unmeasured (R3). Write-watch is not available: guest memory is file-mapping views. |
| S: store log | Codegen logs (address, old value) for sim-thread stores into shared pages while a tick is open | Codegen change; slows stores in that range (R3 measures) |

- **Shared-page rule.** A page written in the same tick by the sim (or its jobs) and by another thread must be restored at byte granularity: S, or a preserve-on-restore byte mask built from R1's map. If neither works, G1 fails. XEX .data/.bss is the likely problem area.

**Feeder.**
- The game's own input record is captured once per real tick, as the absolute 0xFC record before delta coding. It is applied at once, and the game still sends it the normal way.
- Each remote slot is predicted as "repeat last decoded state". Confirmed entries are decoded with the stock decoder into feeder-owned state (R8).
- The confirmed timeline is rebuilt from the stock CombinedInputs plus the consumed count.

**Rollback.**
- After taking in all newly arrived confirmed ticks, the copy finds the earliest tick whose confirmed inputs differ from what it simulated. It restores to that tick and re-simulates to now, in one pass.
- That is at most one rollback per pass, whatever the number of remote players.
- Render tasks are locked out only during the restore step; R6 measures which sim pages the render thread reads.
- Re-simulated ticks re-record their replay frames under the replay lock (sub_82FEC158/sub_82FEC168). The display keeps drawing recorded frames, so a correction shows as a "pop" of the remote skater or puck.

**Side effects during re-simulation** (R4 and R5 complete this list):

| Side effect | Handling |
|---|---|
| Render signal sub_8345AA48 | Suppressed during re-simulation; one signal at the end |
| Replay recorder (frame index module+0x43D8, buckets, decode cache) | Frame metadata is rewound with the sim; decode cache invalidated from the restored index (R5) |
| SFX and commentary | Silent by construction if live SFX come from recorded sound events. If sim code posts them, posts are dropped during re-simulation (R5). |
| Rumble | Dropped during re-simulation |
| Input build, per-tick netcode (sub_831489F8, sub_83145AA0), Blaze pump | Not run in re-simulated passes |
| Sync-record recording (sub_83210970) | Off under prediction; referee digests of confirmed ticks replace it |
| Streaming requests, thread creation, file IO from the sim | Such a tick becomes a barrier tick: no prediction past it (a local stall only) |
| Heap allocations or frees that outlive the tick. Per the simulation map (`digest-3.txt`), a skater taking the ice allocates about 0x5F0 B of per-player AI state machines (sub_8341EC98), and they are freed when the skater leaves (sub_8341EAD0). Every Nhl07AnimPlayer also allocates ANT runtime objects. | With the arena (M), these rewind with the capture. Without it, a restore cannot rewind allocator free lists, so every such tick is a barrier tick. Line changes happen on the fly in live play, so prediction would stall many times a period. G1 then requires R9, or proof that no such allocation falls inside a W-tick window often enough to matter. |

**Depth, window and delay.**
- D = ceil((RTT + b) / 33.3 ms), where b covers margin, pump and jitter: about 20 ms on a clean line, 40 ms when jittery.
- W ≤ 4 ticks (8 sim frames), calibrated per PC at match load and adjusted live.
- d = max(d_min, D − W), with d_min = 0 for 2-player modes.
- Each client's depth depends only on its own RTT and CPU.

**CPU budget, the G1 arithmetic.**
- Per 33.3 ms tick: sim-thread busy = (c + s) + f·(r + (D − d)·(c + s)) must stay at or below 20 ms.
  - c: sim cost per tick (2 frames);
  - s: capture per tick;
  - r: restore;
  - f: rollbacks per tick.
- The 12-byte pad state probably carries raw analog sticks, so a steering human changes it on almost every tick. Plan for **f ≈ 1** whenever any remote human is active. R7 counts the real rate from tick logs without a build.
- W = 4 then needs 5(c + s) + r ≤ 20, which is **c ≤ ~3.4 ms** with s = r = 0.5 ms. W = 2 needs c ≤ ~6 ms.
- Because f is capped at 1, the CPU gate is the same for 2 and 12 players. Team modes differ in how many pops players see, not in CPU.

**Tiers**, chosen per mode at G1 and lowered per PC automatically:
- **A:** W = 4. Own input about 10 ms over offline up to ~100 ms RTT on a clean line (43 ms when jittery).
- **B:** W = 2. Up to ~45 ms RTT, then +33 ms per extra tick.
- **C:** no prediction; the lockstep path.

## 3. What players feel

In plain terms:
- Today, a button press on the relay costs a round trip plus about 45 ms more than offline.
- Phase 2 trims that by about 10 ms and removes the freezes, but lockstep cannot hide the round trip.
- Only prediction makes your own controls feel offline at normal pings. Even then, other players' actions reach you a round trip late; you see a guess first, and it is corrected.

### 3.1 Latency model

All values are estimates until L1 measures them. "Added" means added over offline play on the same PC. Absolute press-to-effect is the offline baseline plus the added figure. The offline baseline is unmeasured; the survey's console norm is 50-67 ms for 60 fps games.

| Term | Meaning | Value (ms) |
|---|---|---|
| S | Sampling: online inputs every ~33 ms (mean wait 16.7) against offline every 16.7 ms frame (mean 8.3) | +8.3 |
| Wt | Wait at the relay for the tick | 16.7 today (random phase). After steering, the margin m: 5 (target) to 15 (jittery) |
| P | Receive pump: runs at most every 16 ms (sub_8314E1A0, on the sim thread) while a copy waits | ~8 (0-16). Whether render rate changes it is unverified: one finding says it runs once per rendered frame, another that the sim thread runs it on its own 1 ms idle loop (L1b, L7). |
| L | Online display lag beyond offline | ~12 clean (8-17), up to ~117 with jitter. ~10 after Phase 2 (L8). Pinned to 0 under prediction. |
| r | The player's RTT to the relay | Remote input uses ½r_A + ½r_B. The table takes equal RTTs. |

Formulas:
- **Relay today, own = remote:** r + S + Wt + P + L = r + 8.3 + 16.7 + 8 + 12 ≈ **r + 45**.
- **Relay today, 9-12 players:** the 66 ms send timer makes S = +25, so ≈ **r + 62**.
- **Peer Versus today:** r + S + P + L ≈ **r + 28**. This assumes both send clocks settle symmetrically, which is unverified. Add a freeze on every late or lost input, and a slowdown when either PC renders below ~31 fps.
- **Lockstep after Phase 2:** r + 8.3 + m + 8 + 10 ≈ **r + 31** (m = 5) to **r + 41** (m = 15). Running the receive pump on every idle pass (part of L7) would save ~7 ms more; unverified.
- **Predicted own input:** S + d·33.3 + ~2 ≈ **10 + 33·d**, with display lag pinned to offline.
- **Predicted remote input:** shown at once as a guess. The real action appears ½r + S + m + ½r + P ≈ **r + 21 to r + 31** after the press.

| RTT (ms) | Peer Versus today | Relay today (≤8 / 9-12 players) | Lockstep after Phase 2 | Predicted own, tier A (W=4) | Predicted own, tier B (W=2) | Predicted remote, corrected after |
|---|---|---|---|---|---|---|
| 30 | 58 + freezes | 75 / 92 | 61-71 | 10 (D=2, d=0) | 10 (d=0) | 51-61 |
| 60 | 88 + freezes | 105 / 122 | 91-101 | 10 (D=3, d=0) | 43 (d=1) | 81-91 |
| 100 | 128 + freezes | 145 / 162 | 131-141 | 10 (D=4, d=0); 43 if jittery (b=40: D=5, d=1) | 77 (d=2) | 121-131 |
| 150 | 178 + freezes | 195 / 212 | 181-191 | 77 (D=6, d=2) | 143 (d=4) | 171-181 |

The predicted figures assume no input shift. Each shift adds 33 ms to own input until shift repair ends it (section 2.4, L7).

Worked examples:
- Relay today at 100 ms: 100 + 8.3 + 16.7 + 8 + 12 = 145.
- Phase 2 at 60 ms with m = 15: 60 + 8.3 + 15 + 8 + 10 = 101.
- Tier A at 150 ms: D = ceil(170 / 33.3) = 6, so d = 6 − 4 = 2, giving 10 + 66.7 ≈ 77.

**Regions** lower r in every column. Even so, lockstep at a well-placed 35 ms still adds 66-76 ms.

### 3.2 Lag isolation

The rule: the relay never waits. Whoever has the trouble pays for it.

| Trouble on player X | X sees | Everyone else sees | Mechanism (status) |
|---|---|---|---|
| High ping | Own input late by RTT + 31-41 ms (lockstep), or 10 + 33·d (predicted) | X's actions arrive late; nothing else | Relay never waits (verified). Prediction depth is per client. |
| Late input (jitter spike) | That input and X's later ones apply one tick late until shift repair ends it (L7: within D + 3 ticks). Under prediction, X's own skater is corrected on each of those ticks. | X's skater repeats its last input for that tick | Empty = repeat, bound into X's copy by the consumed count (verified); shift repair (section 2.4) |
| Hitch (process frozen 0.5-3 s) | Pause, then catch-up at CPU speed | Nothing; no fast-forward | Steering skips missed slots, so no backlog and no catch-up ticks (L7) |
| Low frame rate | Choppier picture | Nothing, once Versus/HUT leave the peer comm | Sim runs on its own thread, up to 10 frames per pass (L12) |
| Weak CPU | Falls behind and catches up at stoppages (lockstep); smaller W, larger d (predicted) | Nothing in play; can hold a faceoff up to the bound | Barrier bound below |
| Stuck at a barrier (SYNCHING, GOOF_OFF end, intro skip) | Copy behind | Team modes: wait up to 3 s, then X is dropped (CPU takes X's positions). Versus/HUT: wait up to 15 s, then decision 7 (Versus) or 9 (HUT) applies. Intro and intermission barriers: 15 s in every mode. | Timed by the relay (if V1 lets it read flag 0x10) or by the referee; executed as a stream entry every copy applies on the same record. Bounds are tuned from L10. |
| Slow at match start: loading, the relay's start gate (AllPlayersReady has no timeout while a loading game keeps sending), ParallelSync points (15 s timeout each, verified) | Copy behind | Team modes: start without X after 60 s (today's load limit), through a Disconnected entry; CPU takes X's positions. Versus/HUT: wait 60 s, then cancel with no result (no forfeit before the puck drop). | Relay timer; bounds tuned from L10 |
| Jittery checker | — | Today: possibly everyone's display lag, up to ~117 ms. From Phase 2: nothing, if L8 confirms the leak and the fix lands. | Display lag taken from each copy's own arrivals |
| Outage longer than the kick rules. Today (Dedicated.cs, verified): 5 s of silence at any time after the start; or, after a 30 s grace, 1 s or more unacknowledged for 10 s in a row, or a 4th silence of 1.5 s or more within 90 s. | Dropped; can watch from Phase 6, or rejoin as a player in 7c (gated) | Team modes: CPU takes X's positions. Versus/HUT: a kick ends a head-to-head relay match, and the leave starts the 30 s forfeit check; 2-player modes get their own thresholds (below). | Native deterministic drop (verified) |

**Kick thresholds for 2-player modes** (Phase 2). The kick rules were tuned for team lobbies. Under them, a Wi-Fi blip that peer Versus survives today could end a ranked relay match in a forfeit. On the relay the opponent never waits, so in Versus and HUT a kick only decides the result. These modes start with a 15 s silence kick (the barrier bound), a 15 s sustained-unacknowledged kick, and no dropout-count kick. The 5 s stall kick, which `NHL_DEDICATED_LAGKICK=0` does not disable, is replaced for them. L4 measures how long peer Versus tolerates an outage today, and the thresholds are tuned until the Phase 2 exit holds: kicks and forfeits per 100 ranked matches no higher than the peer baseline. The outcome of a drop is decision 7 for ranked Versus and decision 9 for HUT.

**The barrier rule.** The server never sets flag 0x10 on behalf of a late player. That copy's flow is not at SYNCHING, so it would part from the others. Slotless copies (referee, spectators, contained clients) instead force the SITCOM state at the players' barrier-exit record.

**Residual couplings:**
- Barriers are bounded, not removed.
- A lagger's actions reach others late. Their skater repeats its last input during an outage, because the stock stream has no "neutral" substitute.
- Relays and referees on one host share it. Core pinning, capacity caps and a lag alarm limit the risk.

### 3.3 Loss

- **Today.** The game's link is reliable, in order and go-back-N. One lost downlink packet stalls that copy for at least one resend cycle (relay timers 150-300 ms), then it fast-forwards. In peer Versus, both screens stop.
- **Phase 0, downlink.** Each packet is sent again with the next one, permanently once L3 passes. A single loss then costs that player about one tick, or nothing if bundling works. Resend timers follow measured RTT (about RTT plus 2 ticks, never below 100 ms).
- **Uplink.** The game bundles unacknowledged inputs (L3 confirms under loss). A lost uplink packet means X's skater repeats for a tick on others' screens; nobody stalls.
- **Bursts beyond the duplicate.** These still cost that player one resend cycle, and nobody else anything. An uplink burst also leaves a backlog at the relay, which shift repair drains at one input per tick (L7: after a 300 ms uplink blackout, backlog ≤ 1 within 300 ms).

### 3.4 Low frame rate and weak PCs

- On the relay, render rate affects only that copy (L12 tests 5-15 fps).
- Peer Versus today slows the whole match below ~31 fps, because input production is tied to rendered frames. Phase 2 ends that by moving Versus/HUT to the relay.
- Under prediction, a PC that cannot afford W re-simulated ticks gets a smaller W and a larger d of its own. A PC that cannot hold 30 ticks/s has its inputs arrive late and repeated: it plays worse, and nobody else notices.

## 4. Consistency

In plain terms: the plan attacks desync three ways. Remove its causes. Detect it within a fraction of a second against the referee. Correct it at the next faceoff for everyone. Nothing the drifted copy does reaches results, the website or spectators.

### 4.1 Prevent

1. **One build and one data set per match.** The per-match identity has four parts: the netcode version, the exe SHA-256, the roster-pack hash, and the hash of any installed data mod the sim reads (database edits, for example). It goes into the game ticket, and Blaze refuses to mix identities (Phase 2). Players are already paired by OSDK_rosterVersion (9d86951), and a roster mismatch was a past desync cause. Today's release gate checks the Windows and Linux channels separately, so mixed builds can meet (verified gap). Releases that change results publish both channels together. The hashes are self-reported, so they guard against version skew, not cheating.
2. **Identical setup.**
   - The relay logs lobby messages with sender and order. The referee and spectators are built from the log.
   - Rosters are sorted by slot if D3 shows per-recipient order differs.
   - Multi-fragment lobby messages are forwarded as one unit per sender (Phase 0): the relay holds other senders' fragments until the message completes. D3 confirms the framing field that marks completion.
   - Owner-local data is taken from packets (D6; the 32e248c class of bug).
3. **Deterministic math.** vlogefp/vlogefp128 (63 sites in gameplay animation, move and team code) call the host CRT's log2f, which is misrounded on ~0.12% of inputs on Windows and may differ under Wine (D1). Phase 2 compiles them to a bit-exact software log2 (D7 measures the effect). MXCSR is restored every pass if telemetry shows it changing.
4. **Frame-rate and pass independence.** One record per pass on every copy (D8) makes the extra-tick-per-pass state (sub_82FEC060) identical on every copy. If D4 implicates frame rate, online play gets a fixed render cap.
5. **GPU channels.** If D5 shows occlusion counts or readback feed the sim, every copy uses fixed values online. That also makes the null-GPU referee equal by construction.
6. **Faceoff reseed.** A later static finding (digest-3) shows that every milestone restore replaces the gameplay seed with a draw from the main RNG (24 B at 0x83B3A88C, drawn mostly by presentation code), unless byte 0x83AC5F70 is set. If presentation draws differ per copy, every faceoff reseeds copies differently. That would fit "drift 2-15 s into play", but it is a hypothesis. D10 tests it. The fix is the same as C1's seed rule (section 4.3).
7. **Input rules.**
   - Guaranteed inputs are never folded, and there are no bursts.
   - The relay validates every input (section 7).
   - Overlapping position masks, which hang every copy's merge today, are resolved the same way on every copy.
8. **Regression.**
   - The replay harness feeds recorded production tick logs to headless copies on Windows and Wine for every release.
   - A mixed-platform rig match runs for every release candidate.
9. **Job threads (D11).** By default, AiModule1 kicks the ANT SceneOpMatrix as EA::Jobs work, and spawns one RunSetupForSceneOpMatrixJob per skater. Worker threads also have their own CRT rand state. At least one worker path can reach the gameplay LCG (lazy FightContext creation). Three of the game's own tunables inline the main worker stages:
   - gDoEvalImmediate = 1 (0x83C92E84): the matrix runs inline instead of KickMatrix;
   - gDoSetupSOMJob = 0 (0x83C93BEC): per-skater setup runs inline;
   - gCollisionUpdateJob = 0: the CollisionReport stage.

   They do not cover every job near the tick:
   - PreparePipeline/ResetPipeline, with the CollisionReport handle left unwaited;
   - ITK_UpdateJob, not waited at its submit site;
   - the rwphysics Simulation and ContactGen job graphs;
   - AnalysisJobPlayerThinking;
   - MoveEverythingBenchJob and UpdateCrowdJob;
   - the FEUpdate job that overlaps AiModule1 unless flag 0x83BF91A4 stays clear.

   The EA animation job groups and GameplaySampleDB waits also still need a job manager. D11 lists every job that runs during a tick and shows each is either inlined or order-independent. It then runs the same tick log in default and single-threaded configurations, on several PCs. Single-threaded ticks cost more CPU per tick, which feeds straight into G1's budget (R3 measures both). The gameplay call to CRT rand (one SITCOM player pick, 0x83325FE8) moves to a sim-owned stream on every copy.
10. **Config parity.** Every gameplay init resets every AI, Physics and Animation tunable to its compiled default. It then applies the TUNER_AI set from `gamedata\gps.big`. So the per-match identity must cover the game data the sim reads, not only the exe. These must also match on every copy, referee included:
    - the online-sim flags (GameModeFlags 0x83AC5F60 +0x10 and +0x12, or gForceOnlineSimMode);
    - the mode value;
    - the OnlineGame service's presence, which the 0x200 tick-skip rule reads.

    Live tunable edits (the in-game tunable editor) are blocked in online matches. The exception is custom friend-game tunables carried in the setup log. Those are re-applied on every copy, referee included, after the gameplay-init reset (sub_828A48A8), because the reset would wipe values set before load. Note: the editor and the runtime dump read and write record+8 today. In the tunable objects checked, that is the type code at object+0x10, not the value. Bools live at object+0x1D.

### 4.2 Detect

- **Fine digest per confirmed tick:**
  - the 41 object bodies, over pointer-free byte ranges chosen from desync traces (D2);
  - the game-state block, score, clock and RNG seed (0x83C875B4).
  - One 64-bit hash plus five group hashes (puck, home skaters, away skaters, goalies, game state) shows what differs. Cost: about 12 KB hashed per tick (estimate, under 0.1 ms).
  - Keyed by stream index, with game time and faceoff ordinal as fields. Only digests with the same stream index are compared.
- **Telemetry first.** From the Phase 2 release, digests go into telemetry and desync traces.
- **Judged in refereed matches.** From Phase 4, clients send batched digests on the authority channel. Detection takes at most a batch interval plus one uplink (~200 ms).
- **The referee is the only judge.** The game's coarse sync records and the relay's SyncVote stay as a logged second opinion and for unrefereed matches. In refereed 3+ player matches, SyncVote judges against the referee, not the majority.
- **Restore acks.** Every copy reports the hash of the milestone it restored at each faceoff, whether kept or loaded.

### 4.3 Correct

| Step | What happens | When | Gates |
|---|---|---|---|
| C1 Faceoff resync | **Payload:** ~20 KB of used bytes, the frame time mgr+0xC, the used length and a section-list hash. It is keyed by stream index and applies at the first barrier exit after the index where the referee entered SYNCHING. (A late send uses the exit record's own index.) **Hash first:** the hash goes out first and repeats in the following packets; the chunked bytes follow. **Sent early:** if F1 shows no in-place patches after SYNCHING entry, the referee sends at its own SYNCHING entry, and the lead is the barrier wait, usually an RTT or more. The referee may also use the game's own presentation skip to reach SYNCHING sooner, if F2 shows its milestone still equals in-step clients'. **Apply:** a hook at sub_83426430 entry compares the copy's own milestone hash with the referee's. If they match, it keeps its own and does not wait. If they differ, it overwrites *(mgr+4) and mgr+0xC with the referee's bytes. **Missing hash or bytes:** the copy holds before consuming the barrier-exit record (found from the 0x10 flags, V1), so its sim thread keeps running passes, the pump and input sends. After 500 ms it keeps its own and reports. **Seed:** the restore re-draws the gameplay seed from the main RNG (section 4.1, item 6), so C1 either carries the referee's 24-byte main RNG state or every copy sets byte 0x83AC5F70. F2 decides which. C1 also erases per-copy differences in stoppage time. | Phase 4 | F1, F2, F3, F4 |
| C2 Flow re-alignment | A drifted copy still in play when the referee stops (it missed the whistle) is told to enter SYNCHING. Its 0x10 follows, and C1 heals it at the real faceoff. A copy that stopped early is already waiting with 0x10 set and rejoins at the real faceoff. | Phase 4 | F5 |
| C3 Mid-play correction | **(a) Pages:** the referee sends the pages that differ at confirmed tick n, and the client loads them as a rollback restore point and re-simulates. **(b) Containment:** otherwise, the client stops simulating, keeps draining records and sending its pad, and shows the referee's replay frames until the next faceoff, with an overlay fallback. | Phase 7b, only if residual drift warrants it | (a) F6, Phase 5 capture; (b) S1, S2, F5 |
| C4 Persistent failure | A client-side failure never voids a refereed match; the referee's result stands. If a client fails C1 at two faceoffs in a row, its account is logged for review. Team modes: it is dropped and CPU takes its positions; the match goes on. Versus/HUT: it keeps playing, because its inputs still drive its skaters in the real game. It plays behind a "resyncing" notice and retries at every faceoff. Only a client that stops sending falls under the drop rules (decisions 7 and 9). A match is voided only on a referee or server failure (section 7.6). | Phase 4 | — |

Two corrections are deliberately not used:
- The game's 2-player rewind is switched off in refereed matches: the 2-player check is neutralised and bit 8 is ignored. A rewind restores each copy's *own* milestone, so it heals nothing that started before the whistle, and it punishes both players for one copy.
- Re-running the same inputs on the drifted PC is never used as a cure: it reproduces systematic drift.

### 4.4 What players see

| Situation | Today | After Phase 2 | After Phase 4 (refereed) | After 7b (if built) |
|---|---|---|---|---|
| 2-player drift | Clock jumps back to the last whistle; the 5th desync disconnects both | Same, rarer | No rewind. Only the drifted player sees a wrong game, and only until the next faceoff. | Wrong for at most ~0.5 s |
| 3+ player drift | Drifted player plays a different game for up to 60 s, then is dropped | Same, rarer | Wrong until the next faceoff; not dropped | At most ~0.5 s |
| Score and clock | Copies can disagree; any member's report is trusted | Same | Exact on every copy after each faceoff; results only from the referee | Exact in play too |
| Unrefereed match | — | — | As after Phase 2 | — |

## 5. Every mode

In plain terms: every mode moves onto the same server path. Matches whose results count always get a referee.

| Mode (OSDK) | Today | Target | Comm and Empty rule | Referee | Results from | Spectator delay | Prediction |
|---|---|---|---|---|---|---|---|
| Versus ranked (1) | Peer, freezes | Relay + referee | 2-player comm with Empty = repeat (L5), or the multi comm for modes 1 and 6 | Required | Referee; forfeit timing from the referee's PlayStarted | 30 s | Phase 5 if G1 |
| Versus unranked (1) | Peer | Relay | Same | Best-effort | Referee if present, else reports | 5 s | Phase 5, refereed matches only |
| Play a Friend (1) | Peer | Relay | Same | Best-effort | Stats | 5 s; host may disallow | Phase 5 (first cohort), refereed matches only |
| HUT online (6) | Peer, no relay switch | Relay + referee | Same (L6) | Required | Referee; HUT season scores | 5 s | Phase 5 |
| Online Team Play (3) | Relay | Relay | Multi comm, native repeat | Best-effort (required if ranked) | Referee if present | 5 s (30 s ranked) | 7a if the tier allows |
| EASHL Drop-In (3 + ClubRules) | Relay | Relay | Multi comm | Best-effort (decision 3) | Referee if present | 5 s | 7a |
| EASHL Club (5) | Relay; first qualifying report decides | Relay + referee | Multi comm | Required once A1-12 and A2-12 pass; best-effort until then | Referee if present, else both clubs' reports | 30 s | 7a |
| Other team modes (7-10) | Relay | As Team Play | Multi comm | As Team Play | As Team Play | 5 s | 7a |

Mode notes:

- **Versus.** The earlier relay trial ran with a bug, fixed 10 s after the revert, that delivered inputs ~2 s late. So "players preferred peer" is weak evidence, but it is respected:
  - every rollout step (unranked, friends, HUT, ranked) needs a week without regression and a blind test against peer (section 8);
  - peer hosting stays a config fallback until retirement.

  The referee and spectators never count as ServerPlayers or toward capacity, so the forfeit rule (ServerPlayers.Count == 2) and the head-to-head rules (_maxClients == 2, mMaxPlayerCapacity ≤ 2) are untouched. Region choice minimises the worse player's RTT and is logged. Friend games carry custom tunables in the setup log, so the referee runs the same values.
- **HUT.** It needs a new topology rule for mode 6. Both clubs' lineups, chemistry and card data reach the referee exactly as other copies receive them. L6 and Phase 3 shadow must show agreement before enforcement.
- **Team Play and EASHL.**
  - 9-12 player lobbies move from the 66 ms send timer to 30 Hz sends if L9 passes, which saves ~17 ms.
  - Barrier waits matter most here, so the bound is tuned on Team Play data first.
  - ClubRules attributes go into the setup log, because the rule hook reads them.
- **EASHL Club.** Lobbies are often full (12), so observers use the feeder route and the aliased local index (section 2.7). Until A1-12 and A2-12 pass, Club matches are refereed best-effort, so an observer failure never blocks one.
- **Prediction** needs a referee in every predicted match (section 1, judges' decision 7). With no free referee, that match runs lockstep.
- **Shootouts, overtime, period ends.** F1 maps which of these pass through faceoff restores. Stretches without restores rely on 7b, if built. A restore at 0:00 takes the period and game-end paths identically on every copy, because every copy loads the same bytes.
- **Flows still to check:**
  - *Pause and instant replay online.* The sim must not tick during a user replay. Whether online play allows either is unknown, so L10 telemetry records them.
  - *Rematch in the same Blaze game.* The game has a RematchStartPeriod path that restores the initial milestone and changes SITCOM state. Whether it passes a barrier is unverified. Until the referee, tick log and results handle a second match per relay instance, Blaze creates a new game for a rematch.
  - *Local guests* (several pads on one PC). A sender with guests counts as one sender controlling several positions, for mask validation and prediction alike.
  - *Joins in progress.* The relay already admits a player joining a match in progress (1448ff3). Before security fix 2 refuses IN_GAME joins, Phase 0 join telemetry must show whether any such joins succeed and are used.

## 6. Spectators

In plain terms: you press Watch, your own game loads the match and shows it with the engine (HUD, commentary, stoppages), a few seconds behind live. The website shows a live 2D rink.

### 6.1 In-game, engine-rendered (Phase 6)

- **Who and what.** Anyone with the launcher, from the website or the launcher's Watch button. Refereed matches only: joins and self-checks need the referee.
- **Role.**
  - The same binary in observer mode (the referee's role, section 2.7).
  - It connects to the host's spectator relay, never the match relay.
  - In Blaze it is in the observer collection: never a ServerPlayer, never counted, fenced from game-mutating RPCs, its reports dropped.
  - Nothing it sends reaches a player.
- **Feed**, delayed by D (the server never sends newer data):
  - the setup log and the tick log;
  - referee milestones with per-slot decode bases;
  - referee digests and events;
  - referee frames on request.
- **Joining at any time:**
  1. Check the per-match identity (section 4.1). A spectator whose exe or roster hash differs is refused, or offered the download. Then load the match from the setup log. A3 decides whether a client can load a match already IN_GAME; otherwise a host-side load path is needed.
  2. Show the referee's replay frames from the next keyframe (at most 267 ms away), with the referee scoreboard, until the first faceoff (S2). If S2 fails, show the scoreboard and 2D rink overlay instead.
  3. At the next faceoff in its delayed timeline: skip to the barrier-exit record, force SYNCHING, and load the referee milestone and decode bases (F5). From then on its own copy runs the match, with full presentation.
  4. Self-check against referee digests every tick. On a mismatch, show frames (or the overlay) until the next faceoff, then rejoin there.
- **Fallback join.** If F5 fails but determinism holds: fast-forward from Ready at speed k (S4), paced at most ~600 records ahead (the game silently drops records past its queues), with rendering throttled. Join time is T / (k − 1); for example, 21 minutes in at k = 8 takes 3 minutes. If k < 4, mid-match joins open only at intermissions.
- **Frames-first option (decision 6).** Spectators could also watch the referee's replay frames throughout, instead of only until the first faceoff. Live display already plays back the replay module's 30 Hz render-state frames, so a spectator would see the referee's live play exactly, with no dependence on determinism or F5. The costs:
  - about 3-8 Mbit/s per spectator (estimate, S1);
  - stoppages and cut-scenes are not recorded, so the picture holds, or an overlay shows, until play resumes;
  - the HUD and scoreboard come from referee data, because the HUD reads sim state, not frames;
  - commentary may be missing;
  - frame playback needs the identical match setup loaded on the spectator's copy, so a mid-match join still depends on A3.

  If S1, S2 and A3 pass, this can ship right after Phase 3, as an early spectator release with a small cap per match. Self-simulation, above, stays the low-bandwidth path with full presentation.
- **Camera.** A broadcast view: a non-Be-A-Pro camera id, or the TV override at camera+0x430 (S3). Presets: broadcast, follow puck, follow a player.
- **Delay and privacy** (decision 6). Ranked and club 30 s (anti-ghosting); otherwise 5 s. Players can see who is watching. Private friend games can disallow spectators.
- **Scale.**
  - Per spectator: a few KB/s, plus ~20 KB per stoppage. Frames flow only during a join (3-8 Mbit/s for a few seconds; estimate, S1).
  - Fan-out runs on the spectator relay's threads, never the relay tick thread. The relay sends synchronously today, so this matters.
  - Capped at 50 per match until load-tested.
- **Not watchable.** Peer-hosted games (a peer host starts only one client, verified). Unrefereed relay matches are not watchable by default. Decision 11 offers a weaker option: a fast-forward join that checks itself against the players' own sync records (carried in Guaranteed inputs), labelled "may drift".

### 6.2 Website

- **Phase 0, from today's data.** Live scoreboard (`/api/live`), an event timeline derived from score changes, and a connection-quality badge per player. No addresses appear.
- **Phase 4, from the referee only:**
  - Content: scoreboard, events (goals with scorer and assists, penalties, period ends), puck and 40 player positions at 10 Hz (body +48/+52/+56 per the desync trace; D2 confirms units), and team colours.
  - Path: referee to match server (server key), then SSE to browsers, delayed by D.
  - Cost: about 2.5 KB/s per viewer (41 objects × 3 coordinates × 2 bytes × 10 Hz).
  - Client live-score pushes are accepted only for unrefereed matches.
  - SSE sends a heartbeat every 15-30 s, to stay under the reverse proxy's and CDN's idle timeouts.
- **Richer website views are your choice (decision 10).** A 3D web view or video costs far more than the 2D rink. Until you choose, the website part of T3 is met only by interpretation.

## 7. Server side

In plain terms: the small central server keeps accounts and matchmaking. Matches move to rented x86 machines near players. Each machine runs the relays, a referee per match, and the spectator feed.

### 7.1 Components and placement

- **Central, on the small ARM64 VM:** Blaze, the match server, the website and the tunnel. These are latency-insensitive, or (the tunnel) retiring from match traffic.
- **Regional game host, x86-64-v3 (AVX2, BMI1/2, FMA, MOVBE):**
  - a provider service that starts and stops relays and referees and reports capacity;
  - relay instances;
  - referee processes;
  - one spectator relay;
  - a log store.

- **Placement** (decision 5). The binaries are built with -march=x86-64-v3, so the ARM64 VM cannot run a referee. There are two options:
  - *Co-located* (shown above): each region's host runs its relays and referees, so every region needs a 16-core x86 host.
  - *Split:* cheap relays in each region (the C# relay already runs on ARM64), with referees on 1-2 central x86 hosts that receive the tick stream over TCP. Only the relay is latency-critical. Split works only if C1's hash still reaches clients before their restore. The early send (F1) gives a lead equal to the barrier wait. That wait must exceed twice the relay-to-referee delay plus the referee's pass time (L10 measures barrier waits). Digests, results, the website and spectators tolerate the extra delay.
- **OS.** Linux with Wine and a virtual display, if D7 and A4 show Wine copies agree with Windows copies after the log2 fix. Otherwise Windows Server, which costs a licence.
- **Region per match.** Blaze already maps ping sites to providers but picks the creator's best site (verified). Change it to the site with the lowest worst-player RTT, then the lowest sum. Never leave a player above 150 ms when another site would not. Log every choice. Each region runs a UDP echo responder, and the launcher pings every region at start.
- **RTT-aware matchmaking.** Placement helps only the players it is given, and matchmaking never prefers players who share a low-RTT site. It first looks for opponents or lobby members whose best common site keeps the worst player's RTT ≤ 80 ms. It widens the search after a wait (30 s to start, tuned from queue times) and logs each widening.
- **Adding regions** (decision 8). Add one when at least 20% of match-minutes have a player above 50 ms RTT who would get under 50 ms there.
- **Gate G2.** Check the user's other server first: CPU flags, cores, RAM, location, RTT to players and traffic allowance.

### 7.2 Cost per match (estimates; A4 and Phase 0 measure)

| Item | 2-player | 12-player | Basis |
|---|---|---|---|
| Relay CPU | < 1% of a core | 1-3% of a core | Today's relay |
| Referee CPU | 0.5-1.5 cores | Same, +10-20% | Estimate. The null command processor still costs ~2 µs per draw at ~1800 draws per frame. |
| Referee RAM | 1-1.5 GB | Same | Estimate |
| Player traffic, with duplicates | ~15 KB/s total | ~1.2-1.4 Mbit/s total | Arithmetic: 11 entries × ~15 B + ~40 B headers ≈ 205 B per tick per recipient, × 30 ticks, × 2 for duplicates ≈ 100 kbit/s per player |
| Authority channel | < 1 KB/s per client, + ~20 KB per stoppage | Same | Digests and milestones |
| Tick log | ~1.5 MB per match | ~9 MB per match | 55-370 KB/min, raw (estimate) |
| Spectator | ~2 KB/s | ~7 KB/s | Estimate |
| Web viewer | ~2.5 KB/s | ~2.5 KB/s | Arithmetic above |
| Referee frames (joins, containment) | 3-8 Mbit/s per stream while active | Same | Estimate (S1) |
| Game files | ~10 GB per host, shared read-only | — | The operator's own disc image |

One 16-core x86-64-v3 host fits roughly 10-30 refereed matches (estimate), about 100x the relay's CPU per match. Bandwidth is not the constraint unless frames are used widely.

**Monthly cost.** These are estimates from the author's knowledge of provider price lists up to mid-2026, not re-checked:
- **Budget dedicated server.** 16 cores / 32 threads (Ryzen 9 7950X class) at a budget European dedicated-server host: about €100-150 a month, plus a one-off setup fee.
- **Cloud VM.** 16 dedicated vCPUs: about €100-200. That is 8 physical cores, so it fits about half as many matches.
- **Hyperscaler.** 16 on-demand vCPUs: about €400-700.
- **Per refereed match-hour** on the budget server at full use: €0.006-0.02 (€125 / 730 h / 10-30 matches). It costs more at low use, because hosts are sized for peak.
- **Regional relays** for split placement: €5-20 a month per region on a small VPS.

| Peak concurrent matches | Required modes refereed (assume half the matches) | Every match refereed |
|---|---|---|
| 10 | 1 host: €100-150 | 1 host: €100-150 |
| 50 | 1-3 hosts: €100-450 | 2-5 hosts: €200-750 |
| 200 | 4-10 hosts: €400-1,500 | 7-20 hosts: €700-3,000 |

Each host range runs from 30 down to 10 matches per host. Add one spare host if a host failure must not stop refereed play (section 7.6). Peak concurrency and the mode mix come from Phase 0 telemetry, and cores per match from A4.

### 7.3 Scaling

- **Relay ports.** 100 ports per host today (17600-17700). When they run out, Blaze treats the game as peer hosted but tells clients "dedicated topology, no server address" (verified). What the client then does is untested, probably a failed connection. The Phase 0 port-use alert work tests it. Widen the range, alert at 80% use, and add hosts.
- **Referee slots.**
  - The provider reports free slots and keeps a warm pool of started referees. A4 measures cold-start time and sizes the pool, so required matches do not wait on a load.
  - Matches that require a referee wait in the queue when none is free; the alternative is to play unranked (decision 3).
  - Best-effort matches run unrefereed.
  - Referee density rises only after A4 is measured and the spin-waits are removed: the timer-queue spin tail, WAIT_REG_MEM yields and 1 ms idle polling.
- **Spectator relay.** Moves to its own process above ~200 spectators per host (estimate).
- **Match server.** One Python process runs the tunnel, HTTP and bot. Telemetry intake and SSE are added next to them. Split them when L13 shows tunnel jitter.

### 7.4 Operations

- **One artifact.** The referee is the client release in server mode, deployed by the same pipeline. Each host keeps the current and previous build and every roster pack still in use, and each referee loads its match's roster pack.
- **Update order.** Builds and roster packs reach referee hosts first, then launchers get them. Matches in progress finish on their build, because the provider deploys by draining (section 7.6). A Blaze restart still ends every match.
- **Host provisioning checklist.**
  - Game files from the operator's disc image, plus their hash.
  - Every roster pack in use.
  - Open UDP ranges for relays, the authority channel, spectators and the echo responder.
  - The provider in Docker Compose with host networking.
  - Game UDP never goes through the reverse proxy or the CDN, because neither forwards it. Only the website and SSE do.
- **Per-match flags.**
  - Per-mode flags: off, shadow or enforce. Separate flags cover referee, Versus-on-relay, steering, prediction and spectators.
  - Set at creation as a Blaze game attribute every copy reads at setup, so all copies switch together.
  - Recorded in telemetry. Turning a flag off affects new matches only.
- **Negotiation.** Authority turns on only when every player's client announces the required protocol and the referee for that build is running. Otherwise the match runs legacy.
- **Health alerts.** All alerts go to the operator through one channel, the match server's bot, and the operator on duty owns them. They fire on:
  - tick interval p99 above 5 ms;
  - referee lag above 1 s, or a missed barrier;
  - a referee or relay crash, or a lost provider heartbeat;
  - digest mismatch rate per match, and results held for review;
  - port use above 80%;
  - match-start failures;
  - spectator relay lag;
  - telemetry gaps.
- **Service levels**, starting targets reviewed weekly:
  - C1 hold p99 ≤ 50 ms for in-step clients;
  - kicks and forfeits per 100 matches no higher than the peer baseline;
  - at most 1 referee crash per 200 refereed matches;
  - rollback depth p99 ≤ W;
  - client crash rate no higher than the previous release's.
- **Logs.**
  - Every line carries the Blaze game id and the relay instance id.
  - Tick logs: streamed off the host as they are written (section 7.6) and kept 14 days, longer for matches with drift. They are needed for referee rebuild, spectator fast-forward and debugging. Storage is 1.5-9 MB per match × matches per day × 14 days; at 500 matches a day that is about 10-65 GB.
  - Raw telemetry: kept 30 days.
  - Crash dumps follow `tools/re/enable_crash_dumps.ps1`.
- **Bad release.** Turn the per-match flag off, or publish a fixed client. The release gate moves everyone onto it.

### 7.5 Security fixes

Several of these are live bugs today.

| # | Fix | Phase |
|---|---|---|
| 1 | GameManager RPCs check membership and role: RemovePlayer, AdvanceGameState, SetGameSettings, FinalizeGameCreation, UpdateGameSession, UpdateMeshConnection. A DISCONNECTED report about another player is accepted only from the topology host or about the host. Today any signed-in connection can remove any player, including a peer host, which ends the game and can start a forfeit. | 0 |
| 2 | JoinGameAsync refuses IN_GAME games. Today such joins change the roster mid-match, re-broadcast Ready and reset everyone's lag grace. From Phase 6 they become spectate requests. First, Phase 0 join telemetry checks that no working in-progress player join depends on them (section 5). | 0 |
| 3 | AddGameParticipant reserves the relay slot first and rolls back on failure. Today it throws GAME_FULL and leaves the player half-added. | 0 |
| 4 | Game reports are accepted only from participants, each writing only its own rows. In refereed matches the referee decides. Unrefereed club games need both clubs to agree, replacing "first report decides". Spectator and referee reports are dropped. | 0, 4 |
| 5 | Relay admission by verified identity instead of a per-address queue (V2). Today a housemate's copy can take a player's reservation. | 2 |
| 6 | Relay input validation: entry sizes; sender slot; flags only in the sender's own slot entry. Lineups travel inside lobby messages the relay does not parse, and in Versus the controlled skater changes with switching. So mask rules use only inputs and the Blaze side attribute '_GI': the mask lies within the sender's team; it does not overlap another sender's mask on the same tick; in team modes it changes only during stoppages. V1 locates the fields and sets the rule per mode. Every rule runs log-only in shadow before it rejects anything. Overlapping masks hang every copy today. | 2 |
| 7 | Flood guard: kick a client whose input rate stays above ~1.2x the tick rate for 10 s. | 2 |
| 8 | Clients resolve overlapping masks deterministically, and honour bit-8 resync only from the checker in 2-player games. Refereed matches ignore bit 8 entirely. | 2, 4 |
| 9 | Per-match identity (section 4.1): netcode version, exe SHA-256, roster-pack and data-mod hashes. The client reports these itself, so they guard against version skew, not cheating. | 2 |
| 10 | Each authority message needs a valid MAC under its recipient's own key and a sequence number inside its window. It must also come from the relay endpoint the client plays through (section 2.5). A forged correction would rewrite a client's state, so this is mandatory. Test: a second, legitimately admitted client cannot get a forged milestone accepted. | 4 |
| 11 | Referee and spectators are never members. Nothing they send reaches players. Spectator feeds are authenticated by game ticket, delayed by the server, rate-limited and free of addresses. | 3, 6 |
| 12 | Live-score pushes from clients are accepted only for unrefereed matches. | 4 |
| 13 | Blaze rejects player names that start with '@', in every configuration. Observers rely on '@' being reserved. But XboxLoginAsync takes the client's gamertag as-is when RequireVerifiedPlayers is off, which is the code default (production setup turns it on; verified). An '@' player would be missing from every copy's setup lists while present in the relay mask, and its inputs (game index -1) crash copies. | 0 |
| 14 | No new credential is derived from Blaze session keys, which are a fixed prefix plus the account id (verified). | 0 |
| 15 | Telemetry, `/api/netstats` and `/api/desync` uploads drive rollout and purchase decisions. They are authenticated by game ticket and rate-limited, and per-account outliers are dropped. | 0 |
| 16 | The relay answers resend requests (bursts of up to 24 packets, verified) only from admitted endpoints, so it cannot amplify traffic toward forged sources. | 2, with V2 |
| 17 | Regional hosts: per-source rate limits on every open port, plus the provider's DDoS filtering. | 3 |

**Residual risk.** A malformed input that crashes the game's decoder crashes every copy, the referee included. The relay validates only known fields. The probe build should fuzz the decoder (part of V1).

### 7.6 Server failure

A regional host takes its provider, relays, referees, spectator relay and local log store down together. Centrally, Blaze and the match server can fail. Three verified facts shape the design:
- **Blaze restarts.** Blaze sends ResetAllInstances to every provider when it starts, and it holds games and sessions in memory. A Blaze restart therefore ends every match, wherever its relay runs.
- **The forfeit guard.** ResultForwarder.DecideForfeit cancels a ranked forfeit only when the opponent's Blaze session has also ended. That covers today's in-process relay crash, which takes Blaze down with it. It does not cover a relay that dies while Blaze stays up: a regional host, or one failed instance. The first player whose game leaves is then charged a forfeit.
- **Result posts.** They are sent once; a failed post is logged and lost.

The design:
1. **Heartbeat and void rule.** The void rule ships in Phase 2, before ranked Versus moves to the relay, because a relay instance can also fail inside a Blaze that stays up. The heartbeat ships before any relay runs outside the Blaze process. The provider link carries a heartbeat, declared lost after 5 s, and an event for every instance that ends abnormally. When a relay, its host or its provider is lost, Blaze marks the affected games as server failures: void, no forfeit, no rating change. Any pending forfeit for those games is cancelled. The same link carries PlayStarted, which today is only an in-process event. Test: kill the relay in a ranked rig match, and in another run its host process. Neither run may produce a forfeit or a rating change.
2. **Tick logs off the host.** The provider streams each tick log to the central log store as it is written, a few KB/s per match. If only the referee fails, or under split placement only the referee's host, another referee rebuilds from the log (A5, S4). The result then still comes from a referee. If the relay fails, the match is void (rule 1).
3. **Where relays run, and deploys.** Unrefereed relays stay in the Blaze process on the central VM until regional hosts exist (Phase 3). After that, every relay runs in a provider. Providers deploy by draining: the new build starts beside the old one, and the old one takes no new matches and exits when idle. Blaze restarts only when idle or in an announced window. The matches a Blaze restart or a central VM outage ends are void.
4. **Results survive outages.** Result posts are retried with backoff and queued on disk while the match server is down. They are idempotent and keyed by match UUID, so the match server ignores a repeat.

## 8. Phases

In plain terms: first build the tools and measure. Then run the experiments that could kill parts of the plan. Then ship in steps that each help players on their own. Every phase ends by updating `documentation/archive/status-2026-11-29.md` (done, verified vs untested, known bugs, next steps, commands to run and test) and committing it.

### 8.1 Experiments and gates

"No build" means it runs on the shipped game or on the servers. "Kills" names what a failure removes or forces into a fallback (section 9).

| ID | Question | Build? | Kills / decides |
|---|---|---|---|
| **R1** | Pages and bytes written per tick, by region and writing thread. Which pages the sim and another thread both write in one tick, with byte ranges. | Probe | Rollback (shared pages); capture mechanism |
| **R2** | Sync-test: restore 1-6 ticks back and re-simulate, every tick, over ≥10 full rig matches (2-player and team), stoppages included. Compare region hash and fine digest; rendering and audio on; check other threads' bytes are untouched. | Probe | Rollback; prediction through stoppages |
| **R3** | Sim cost c per tick (mean, p95, p99), capture s, restore r, re-sim throughput, fault cost; ≥3 CPU classes, Windows and Proton | Probe | Tier A/B/C |
| **R4** | Kernel imports, jobs, streaming, file IO and allocations that outlive a tick, from the sim during ticks; flags written into own input in live play; classify each | Probe | Rollback; barrier ticks |
| **R5** | Restored ticks re-record cleanly (index, buckets, decode cache); SFX source; silent re-sim | Probe | Rollback glitches |
| **R6** | Which sim pages the render thread reads during a tick | Probe | Render lock length |
| **R7** | Misprediction rate f: share of ticks where any remote's input changed (needs V1's decode of the changed-pads mask) | No build | CPU budget |
| **R8** | Feeder seam: decode confirmed entries with the stock decoder into feeder-owned state and push merged records to the OCUQ, with the comm bypassed | Probe | Rollback; observer feeder |
| **R9** | Simulation arena: list every allocation and free during live play by path (sub_82E53E80, category adapters, ANT wrapper 0x83AA20F8, RenderWare hooks) and by thread; find a routing rule that captures all sim state and no presentation state; prototype the arena and pass R2 with captures taken from it | Probe | Rollback capture route (M); cross-copy page correction (7b) |
| **D1** | log2f digests on Windows 11/10 and Proton/Wine (existing script) | No build | Ranks the log2 cause |
| **D2** | Desync forensics: first diverging object and field, time since faceoff, platform grouping, pointer-free byte ranges for hashes | No build | Hash ranges; cause ranking |
| **D3** | Roster order per recipient; lobby-fragment interleaving at the relay; the framing field that marks a message complete | Servers | Setup fixes |
| **D4** | Copies capped at 30, 60 and uncapped fps | No build | Render-cap fix |
| **D5** | Occlusion queries off on every copy; readback off on one | No build | GPU fix; referee on a null GPU |
| **D6** | Owner-local setup data (club, custom pros) | No build | Setup fixes |
| **D7** | Deterministic log2 on a mixed Windows/Wine pair | Build | Wine referee hosts; cross-platform drift |
| **D8** | One merged record per pass on every copy: identical tick counts in non-interactive sequences | Probe | Drift fix; rollback boundary |
| **D9** | Shipped vk-opt/pgo flags stay in step: 3 copies, 10 minutes, 0 differing records | Build | Every client release |
| **D10** | Faceoff reseed: the main RNG state and the re-drawn seed at every faceoff restore, compared across copies on different PCs | Probe | Drift cause; C1 seed rule |
| **D11** | Job threads: one tick log run with gDoEvalImmediate, gDoSetupSOMJob and gCollisionUpdateJob at their defaults and single-threaded, on 3 PCs; digests compared; CPU per tick for both | Probe | Drift cause; required single-threaded mode; G1 budget |
| **A1** | A slotless copy fed every slot's entry stays in step for whole Team Play and Versus matches. **A1-12:** a recorded 12-player production tick log (Phase 0) fed to a referee matches the players' sync records. | Probe | Referee; spectators; Club refereeing |
| **A2** | An '@' member with preset local index sets up and loads; players unaffected; its seed and Blaze attributes equal the players'. **A2-12:** the same in a full 12-member lobby (volunteers or synthetic members) with the aliased index, the checker comparison and own-flag writes disabled. | Probe | Referee; spectators; Club refereeing |
| **A3** | A client loads a match already IN_GAME (or PRE_GAME then IN_GAME) | Probe | Mid-match spectator load path |
| **A4** | A null-GPU referee stays in step with real clients (Windows, then Wine); CPU, RAM, matches per host; cold-start time into a match | Server build | Referee enforcement; host OS; cost; warm pool |
| **A5** | One recorded tick log evaluated twice on the referee host under different loads gives identical digests | Probe | Authority at all |
| **A6** | Render cap of 10-30 fps on the referee never stalls the sim or changes frames | Server build | Referee density |
| **A7** | Re-add a dropped slot at a faceoff record with a RosterUpdate | Build | Reconnect as a player |
| **A8** | Camera gating: log NHLCameras vfn 0x280 on every tick on player copies and on a slotless copy (broadcast camera); they must match on every tick where pads apply | Probe | Referee; spectators |
| **F1** | Milestone take and restore timing, used size, in-place patches against SYNCHING entry, the lead an early send would give, faceoff intervals, shootout and overtime paths | Probe | When the referee can send; split placement |
| **F2** | In-step copies' milestones are byte-identical; A's milestone loaded into B keeps B in step, with the main RNG carried or byte 0x83AC5F70 set; a referee that skips presentation still produces the same milestone | Probe | Faceoff resync; seed rule; referee skip |
| **F3** | State outside the milestone, perturbed on B, is re-derived at the faceoff | Probe | Faceoff resync |
| **F4** | Holding ≤ 500 ms before the barrier-exit record is safe, and input sends continue during the hold | Probe | Bounded wait |
| **F5** | A frozen or drifted copy forced into SYNCHING at the exit record, loaded with milestone and decode bases, continues in step | Probe | Flow re-alignment; spectator faceoff join |
| **F6** | Sim-state guest addresses match across copies (desync traces first, then page hashes) | No build, then probe | Page correction (7b) |
| **L1** | Press-to-effect, own and remote: (a) scripted presses vs captured frames; (b) probe chain (pad sampled, record consumed, replay frame recorded, frame presented), validated by a LagSim +50 ms step reading +50 ± 5 ms | (a) no build; (b) probe | Every feel claim |
| **L2** | Feel budget: blind ratings of LagSim-delayed play against offline | No build | How much T1 lockstep can meet |
| **L3** | Loss at 1, 2 and 5% with duplicates on and off; downlink bundling accepted; uplink bundling under loss | No build | Loss handling |
| **L4** | Stock relay Versus with one uplink held 1 s: does the other copy wait? Peer Versus with holds of 3, 5, 10 and 20 s: does play resume, and when does the game give up? | No build | Versus route; 2-player kick thresholds |
| **L5** | Patched 2-player comm (or multi comm for modes 1 and 6) keeps the other copy moving; repeated inputs decode identically | Build | Versus/HUT on the relay |
| **L6** | HUT on the relay: setup, chemistry, play, results, leaves | Build | HUT on the relay |
| **L7** | Send steering converges, never bursts, no catch-up after a 3 s suspend; own estimate good enough; receive pump on idle passes. Shift repair: after one late input, phase is restored within D + 3 ticks; after a 300 ms uplink blackout, backlog ≤ 1 within 300 ms; no press lost. Stoppages, intermissions and 9-12 player lobbies: the 4-empty-tick pause still fires and copies stay in step. | Build | T2; P cut |
| **L8** | Does a jittery checker raise everyone's display lag? | Build | Display-lag fix |
| **L9** | 30 Hz sends with 9-12 players | Build | Big-lobby latency |
| **L10** | Waits per slot at every barrier: stoppages, intermissions, the relay's start gate, ParallelSync points and loading; online pause and instant-replay use | Telemetry | Barrier and start bounds |
| **L11** | What others see during catch-up ticks | No build | Baseline |
| **L12** | Render rates of 5-15 fps; software-rendered Wine copy as a rig member | No build | Low-fps isolation; rig |
| **L13** | Tunnel forwarding delay under website load | Servers | Match server split |
| **S1** | Replay-frame sizes per section, 6v6 | Probe | Frame bandwidth |
| **S2** | Inject A's frames into B on one PC (pointer sections off, then remapped; HUD, audio, stoppages) | Probe | Frame join; containment |
| **S3** | Broadcast camera with no local skater | Probe | Spectator view |
| **S4** | Fast-forward speed k with rendering throttled; phases that wait on wall time | Probe | Fallback join; referee rebuild |
| **V1** | Wire-input decode: where mask, slot, flags and changed-pads sit; whether any slot's bit 8 triggers a resync; decoder fuzz | No build (INPUTDUMP), then probe | Relay validation; R7; barrier timing at the relay |
| **V2** | Relay identity and NAT rebinding | Servers | Admission fix |
| **B1** | Blind feel test: predicted d = 0 vs d = 1 vs lockstep relay, randomized per match, friends cohort | Phase 5 build | Prediction defaults |

| Gate | Passes when | Owner |
|---|---|---|
| **G0** | The user approves the build toolchain. This covers LLVM, the Vulkan SDK, and the ReXGlue SDK build plus codegen from the user's `default.xex` (~10-15 GB, 1-2 h). It also covers the .NET 8 SDK: this PC has only .NET 10, and `tools/blazeserver/global.json` pins 8.0.x with latestMinor. | User |
| **G1** | Rollback go/no-go, decided per mode: R2 has zero mismatches; R1 shared pages are handled; R4 is fully classified; R5 is clean; R9 passes, or no allocation that outlives a tick falls inside a W-tick window often enough to matter; D11 shows every in-tick job inlined or order-independent; R3 meets the tier A or B budget on a Mid-class CPU (assumption 8), with Proton documented. | Phase 1 record |
| **G2** | An x86-64-v3 host is available in a suitable location | User / budget |
| **G3** | Referee enforcement: A1, A2, A4 and A5 pass, and Phase 3 shadow exits | Phase 3 |
| **G4** | Faceoff resync: F1-F4 pass | Phase 1 / 4 |

### 8.2 Order and dependencies

Effort is in developer-weeks for one experienced developer (assumption 7), as a range with a confidence level.

| Phase | Needs | Can run alongside | Effort | Confidence |
|---|---|---|---|---|
| 0 Groundwork | G0 for track 0B only | — | 0A: 4-8; 0B: 2-4 after G0 | Medium |
| 1 Kill-or-go experiments | 0B probe build | 0A | 12 (rollback, time-boxed) + 6-10 | Low |
| 2 No more freezes | Phase 1's L, D7-D9 and V1 results (not G1) | Phase 1 rollback track | 8-14, plus ≥ 4 rollout weeks | Low to medium |
| 3 Referee in shadow | A1, A2, A5, A6, G2; A4 runs here; A3 only for spectators | 2 | 10-18 | Low |
| 4 Referee authority and faceoff resync | 3 exit, G4 | 5 build and pilot | 8-14 | Low |
| 5 Prediction for Versus/HUT | G1 tier A/B, 2; rollout needs 4 | 4 | 12-30 | Very low |
| 6 In-game spectators | 4; S2-S4, F5, A3 | 5 | 6-12 | Low |
| 7 Conditional extensions | Each has its own trigger | — | 4-20 per part | Very low |

Phases 0-4 and 6 total 56-92 developer-weeks, about 13-21 months.

### Phase 0: Groundwork (toolchain, test rig, telemetry, server-only fixes)

- **Goal.** Be able to build and measure; get a baseline for every number in this plan; ship the server fixes that need no game build.
- **Work, track 0A** (no game build; starts now; every change behind a config flag):
  - **Telemetry**, posted as JSON lines to a new match-server endpoint keyed by Blaze game id:
    - relay, per player: RTT, jitter, uplink gaps, resend requests and retransmits, input arrival offset against the tick, backlog and folds, Empty ticks, catch-up ticks caused, silences, lag kicks with reason, time to Ready;
    - relay, per match: tick interval p50/p99/max, back-to-back ticks, SyncVote events;
    - tunnel per pair: rates, gaps over 100 ms, RTT;
    - Blaze: mode, topology, versions and platforms, roster order per recipient (D3), joins, leaves, reporters.
  - Admin dashboard. On the website: quality badges and event timelines.
  - **Tick log.** Setup, lobby messages with sender and order, roster updates, Ready, and every tick as sent, including catch-up ticks and gaps. Sampled matches first.
  - **Rig tools:**
    - LagSim per-player profiles (delay, jitter, loss, burst loss, hitch, seeds);
    - a synthetic relay client;
    - a run report giving pass/fail from sync records;
    - scenario scripts: faceoff, carry, pass, shot, whistle, line change, goal, period end, held uplink, suspend, fps cap, loss bursts.

    These build on `scripts/e2e/online_local.ps1` / `online_test.ps1 -Otp` (up to 4 copies), `NHL_DEV_PAD`, `NHL_DEDICATED_LAG` and `NHL_FPS_CAP`.
  - **Server fixes:**
    - security fixes 1-4 and 13-15 (section 7.5);
    - lobby fragments forwarded as one unit per sender (section 4.1);
    - permanent downlink duplicates (after L3) and RTT-based resend timers;
    - the precise 30.000 Hz tick with re-anchoring (section 2.4);
    - relay work isolated from Blaze work, with GC settings;
    - retried, idempotent result posts (section 7.6);
    - a port-use alert, and a test of what clients do when no port is free;
    - logging for D3 and V2.
  - **No-build experiments:** D1, D2, D4, D5, D6, L1a, L2, L3, L4, L11, L12, L13, R7 (after V1's INPUTDUMP decode), F6 first step.
  - **Optional, after L4:** server-hosted Versus as an opt-in for friends, through the existing VersusOnGameServer path, to collect relay-Versus data.
  - **G2 check:** the other server's CPU flags, cores, RAM, location and RTT to players.
- **Work, track 0B** (after G0):
  - Install the toolchain. Build the dev variant and the shipped vk-opt/pgo variant.
  - Run D9.
  - Make a **probe build**, never shipped, with:
    - the L1b latency chain;
    - a sim CPU counter (c per tick, frames per pass);
    - fine digest and group hashes;
    - a `/api/netstats` upload.
  - **Second machines:** a Linux/Proton PC and an AMD PC from volunteers, plus the other server under Wine if G2 passes (software Vulkan until server mode exists; L12 validates).
- **Exit criteria:**
  - **Baseline report:** RTT distribution; stall proxies per mode; drift per 10 match-minutes by mode and platform; catch-up ticks; tick jitter; input sizes; misprediction rate f; press-to-effect (own and remote) per mode at 4 RTT profiles with confidence intervals; feel budget; peak concurrent matches.
  - L1b reads a LagSim +50 ms step as +50 ± 5 ms.
  - D9 passes.
  - Each security fix has a test that fails before the fix and passes after; existing server tests pass.
  - Telemetry covers ≥ 95% of relay matches for two weeks.
  - 50 synthetic matches on one host keep the tick interval p99 within 2 ms of 33.3 ms.
  - With LagSim 2% downlink loss, resend requests from the lossy copy fall ≥ 90%, and sync results do not change.
- **Depends on.** G0 (0B only). L3 before permanent duplicates.
- **Ships to players:**
  - closed exploits (anyone removing players, changing settings or joining matches in progress);
  - fewer quarter-second freezes for lossy Team Play/EASHL players;
  - a steadier tick;
  - live quality badges and goal timelines on the website.

### Phase 1: Kill-or-go experiments

- **Goal.** Settle every fact that could kill an approach before building it: rollback (T1), the referee (T3, T4), faceoff resync, the observer role and Versus on the relay.
- **Time box.** 22 weeks for the whole phase with one developer (18-22 developer-weeks of work; about 14 weeks with two people on separate tracks). The rollback track (R1-R9, D8, D11) is boxed at 12 weeks within it. An experiment with no verdict by then counts as failed for planning, and its fallback (section 9) applies.
- **Work.** All in the probe build. Ordered by what a failure kills:
  1. **Rollback** (time-boxed; section 10):
     - R1 through a temporary write-protect pass, with the SDK's access-violation callback extended for the probe;
     - R2 using whole-region copy as the restore;
     - D11 first, because the single-threaded tick cost it measures sets the R3 budget;
     - R9, the simulation arena, which decides whether line changes become barrier ticks;
     - R3, R4 (extend `src/online/import_trace.gen.cpp`), R5, R6, R8, D8;
     - reuse `HashGuestMemory` in `src/netplay.cpp` and `tools/re/netplay_page_diff.py`.
  2. **Referee and observer:** A1, A2, A3, A5 and A8 (A5 needs only the feeder and a rendered copy); A1-12 and A2-12 when a 12-player log and volunteers exist.
  3. **Faceoff:** F1-F5 and D10, using the serializer's built-in section trace for F2's section-list hash.
  4. **Versus/HUT on the relay:** L5, L6.
  5. **Determinism:** D7 and V1; rank D1-D6 by evidence.
  6. **Spectator frames:** S1-S4 (none kills a core path).
- **Exit criteria.**
  - Every listed experiment has a verdict with evidence.
  - A decision record names:
    - G1 per mode (tier and capture mechanism);
    - the referee route and host OS;
    - G4;
    - the observer and spectator join routes;
    - the Versus route (patched 2-player comm or multi comm);
    - the fixes for Phase 2.
- **Depends on.** Phase 0B. Second PCs.
- **Ships to players.** Nothing directly. The decision record decides what is built.

### Phase 2: No more freezes (first client release, lockstep path)

- **Goal.** Every mode server-clocked under the never-wait rule. No input bursts and no catch-up fast-forward. Versus and HUT stop freezing.
- **Work.**
  - **Versus/HUT on the relay.** Topology rule for modes 1 and 6. Empty = repeat by the Phase 1 route, enabled per match by a Blaze attribute. 2-player kick thresholds (section 3.2). Relay failures void the match (section 7.6, rule 1) before ranked moves. Rollout: unranked, friends, HUT, then ranked. Peer stays a config fallback.
  - **Send steering with shift repair** (L7); the relay drops catch-up ticks for steered matches.
  - **Start bound** at the relay (section 3.2).
  - **Pump and display.** The receive pump on idle passes, if L7 shows it is safe. Display lag from own arrivals, if L8 shows the leak.
  - **Big lobbies.** 30 Hz sends with 9-12 players, if L9 passes.
  - **2-player sync records.** Both copies send them; the relay logs mismatches; the game's own check is unchanged.
  - **Client telemetry**, posted at match end and on desync:
    - fps histogram, sim stalls, frames per pass;
    - render lag, input intervals, own wait;
    - rewinds, barrier waits (L10), and each faceoff restore's time after its exit record (for the Phase 3 hold estimate);
    - MXCSR changes;
    - platform, UCRT version, CPU and FMA3 support;
    - a digest summary.
  - **Result-changing fixes**, behind a netcode version bump and published on both channels together:
    - deterministic log2;
    - D8, if it removes batching dependence;
    - D4 and D5 fixes, if implicated;
    - tag-only check differences ignored, if telemetry shows them.
  - **Security fixes 5-9 and 16.**
  - **Barrier bounds** at the relay, only if V1 lets it read 0x10 and L10 shows waits over 1 s in more than 1% of stoppages. Otherwise the referee times them in Phase 4.
- **Exit criteria.**
  - **Rig, relay Versus and HUT.** With one uplink held 1 s, 4 s and 10 s, the other copy keeps ≥ 58 sim steps/s and 0 records differ. The 10 s hold runs under the new 2-player thresholds; today's 5 s stall kick would end it.
  - **Rig, low fps.** One copy capped at 20 fps leaves the other's speed within 2% of 60 steps/s.
  - **Rig, suspend.** After a 3 s suspend: backlog ≤ 1 input, and no catch-up tick.
  - **Rig, shift repair.** The L7 exits: phase restored within D + 3 ticks after one late input; backlog ≤ 1 within 300 ms after a 300 ms uplink blackout; no press lost.
  - **Rig, clean matches.** Clean 10-minute matches in every mode: arrival offset within ±5 ms p95, backlog ≤ 1 p99.
  - **Production, at each rollout step.** One week per step:
    - Versus/HUT stall time ≤ 10% of the peer baseline;
    - kicks and forfeits per 100 ranked matches no higher than the peer baseline;
    - drift and rewinds no worse;
    - relay rated not worse than peer at equal RTT in a blind rig test.
  - **Mixed platforms.** A 30-minute mixed Windows/Wine rig match has 0 differing records, if log2 was the cause.
- **Depends on.** D9, L4-L9, D7, V1, V2. Not G1, and not the referee.
- **Ships to players.**
  - Versus and HUT stop freezing when the other player lags, loses packets, hitches or runs at low fps.
  - Nobody sees a fast-forward after someone else's hitch.
  - Relay inputs arrive about 10 ms sooner.
  - Fewer cross-platform drifts.

### Phase 3: Referee in shadow

- **Goal.** One headless referee per relay match, as capacity allows, following the timeline exactly and measuring who differs. Nothing players see changes.
- **Work.**
  - **Server mode** (section 2.7).
  - **Observer role:** the '@' entry; the preset index (aliased in full lobbies, with the checker comparison and own-flag writes off); suppressed posts; a front end that does not kick itself; the feeder; and forced state at exit records.
  - **Blaze:** an observer collection with its own NotifyGameSetup.
  - **Relay:** a referee pipe; observers kept out of AllPlayersReady, the roster mask, CombinedInputs, catch-up, SyncVote, kicks and PlayStarted.
  - **Provider on the x86 host:** per-instance directories and identities, core pinning, a watchdog, rebuild from log, a warm referee pool, the heartbeat, off-host tick logs and drain deploys (section 7.6).
  - **Authority service in shadow:** referee vs players' sync records and digests; referee lag, CPU and barrier waits logged. Per faceoff it also logs the C1 hold that would have happened: when the referee's hash would be ready, against when each client reached its restore (client telemetry).
  - **Hosting:** refereed matches' relays move to the x86 host; region selection by worst-player RTT; RTT-aware matchmaking; security fix 17.
- **Exit criteria.**
  - **Rig.** Referee digests, records and milestones equal the in-step players' for ≥ 20 full matches per mode.
  - **Failure.** Killing the relay, or its host process, in a ranked rig match gives no forfeit and no rating change.
  - **Production shadow, two weeks.** Wherever players agree among themselves, the referee:
    - agrees on ≥ 99.9% of judged ticks;
    - never misses a barrier exit;
    - keeps its lag p99 under 100 ms.
  - **Rebuild.** A rebuild from the log gives identical digests (A5).
  - **Cost.** Cores per refereed match (p95) stay within the ceiling you approve in decision 3. Otherwise referee scope shrinks to ranked matches only.
- **Depends on.** A1, A2, A4 (run here), A5, A6, G2.
- **Ships to players.** Nothing visible. The project learns, per match, who drifts, when and why, and what refereeing really costs.

### Phase 4: Referee authority and faceoff resync

- **Goal.** Results and live data come only from the referee. Every copy ends every faceoff restore on the referee's milestone. Rewinds end in refereed matches.
- **Work.**
  - **Rollout controls.** Per-mode off/shadow/enforce flags; negotiation with legacy fallback.
  - **Results from the referee:** score, player lines, ranked rating, forfeit timing, HUT season and club records, and the drop outcomes of decisions 7 and 9. Client reports become cross-checks.
  - **Live feed** and the website 2D rink (section 6.2).
  - **Authority channel**, with per-client keys (section 2.5).
  - **Corrections:** C1 (hash first, sent early) and C2; native rewinds off; C4.
  - **SyncVote** judges against the referee.
  - **Barrier bounds** timed by the referee, if Phase 2 did not ship them at the relay.
  - **Security fixes 10 and 12.**
- **Exit criteria.**
  - **Rig.** A client perturbed in play (puck moved; an AI field changed) agrees exactly with the referee after the next faceoff in all of ≥ 30 trials.
  - **Production restores.** ≥ 99.9% of restores end on the referee's milestone (kept or loaded), confirmed by a matching ack. In-step clients' hold p99 ≤ 50 ms. No drift episode crosses a faceoff. Zero 2-player rewinds in refereed matches.
  - **Results.** In ≥ 200 production matches where no copy drifted, the referee's results equal the players' scoreboards, and no result is held for review.
  - **Security.** A second, legitimately admitted client cannot get a forged milestone accepted.
  - **Website.** It shows referee data for every refereed match.
- **Depends on.** G3, G4 (F5 for C2), V1.
- **Ships to players.**
  - Trustworthy results and live scores.
  - A live 2D rink on the website.
  - No more clock-jump rewinds.
  - A drifted game snaps back at the next faceoff instead of being dropped.

### Phase 5: Prediction and rollback for Versus and HUT (only if G1 chose tier A or B)

- **Goal.** Own controls within ~10 ms of offline up to ~100 ms RTT on a clean line (tier A) in Versus and HUT.
- **Work.**
  - **Engine work:**
    - the G1 capture mechanism, with the shared-page rule;
    - the feeder (R8);
    - rollback and the side-effect table;
    - the render lock only during restore;
    - per-client D, W and d with CPU calibration;
    - display lag pinned to offline;
    - the prediction stop at whistles;
    - sync-test mode kept as a per-build CI check.
  - **Metrics:** rollbacks per second, depth histogram, re-sim ms, capture ms, pop size, and own-input delay by probe.
  - **B1 blind tests,** then rollout: friends, unranked, HUT, ranked. Every predicted match has a referee. In the friends pilot at least a shadow referee is enough, and drifted matches are left out of B1. After the pilot the referee enforces.
  - **Transport trigger.** Build the new absolute-input channel only if, under 1-2% loss and typical jitter, either of two things happens more than once a minute per player: confirmed ticks arrive later than W, or an input shift survives shift repair.
- **Exit criteria.**
  - Probe-measured own-input delay ≤ 15 ms over offline at RTT ≤ 100 ms on a clean line, with d = 0, on Mid-class PCs (tier A), or the tier B equivalent.
  - Sim-thread busy p99 ≤ 20 ms per tick, and no frame delayed more than 2 refreshes by a rollback at p99.
  - Sync-test passes on every build.
  - Referee mismatch rate no higher than lockstep.
  - B1: rated equal or better than lockstep at the 95% level; otherwise defaults change and the test repeats.
- **Depends on.** G1, Phase 2; Phase 4 for rollout.
- **Ships to players.** T1 for Versus and HUT: offline-like own controls at typical pings. Remote actions still arrive a round trip late, shown first as a guess.

### Phase 6: In-game spectators

- **Goal.** Anyone can watch any refereed match in the engine, join at any time, and always see the referee's match.
- **Work.**
  - **Spectator relay.**
  - **Blaze:** spectators in the observer collection; IN_GAME joins become spectate requests.
  - **Client:** spectate mode, broadcast camera, and Watch buttons on the website and launcher; spectator lists visible to players; friend games can disallow spectators.
  - **Join flow** and self-check (section 6.1), with fast-forward as the fallback.
  - **Security fix 11.**
- **Exit criteria.**
  - ≥ 50 joins at random times per mode show a live view within load time plus one keyframe (with S2), or plus the time to the next faceoff (without).
  - Digest agreement with the referee is ≥ 99.9% after the first faceoff.
  - 50 spectators on one match leave the players' tick lateness p99 within +2 ms and their stall time within +5%.
- **Depends on.** Phase 4, A3, S2-S4, F5.
- **Ships to players.** T3: engine-rendered spectating, joinable at any time and checked against the referee.

### Phase 7: Conditional extensions

Each part starts only when its trigger is met.

| Part | Trigger | Work | Exit | Depends on |
|---|---|---|---|---|
| 7a Prediction in team modes | G1 tier allows it and Phase 5 metrics are good | Phase 5 design with up to 11 remotes; a multi-PC 6v6 cohort (the one-PC rig caps at 4 copies); d_min chosen by B1 | Own-input delay ≤ 43 ms over offline at RTT ≤ 100 ms on Low-class PCs; no T2 regression | R3 on Low-class CPUs |
| 7b Mid-play correction | More than 1 in 50 refereed matches show a mid-play mismatch lasting over 2 s (tunable) | C3: pages if F6 holds and Phase 5 capture exists; otherwise containment with referee frames (S2), with the overlay fallback | No client shows a game differing from the referee for more than ~0.5 s | F6 or S2 |
| 7c Reconnect as a player | A7 passes | Slot held under CPU control; the player reloads through the spectator path and is re-added at a faceoff record | A killed client controls its skater again after the next faceoff, in all of ≥ 30 trials | A7, Phase 6 |
| 7d More regions | The section 7.1 rule | Another region: a small relay host (split placement) or an x86 host (co-located; decision 5) | ≥ 80% of match-minutes with every player ≤ 50 ms, or the best the geography allows | Cost approval |
| 7e Retire legacy | 4 weeks at parity on every metric | Remove peer Versus/HUT and catch-up ticks from shipped builds | No rise in failed matches | — |
| 7f Sim-only server copy | Phase 3 measures cores per refereed match above the ceiling in decision 3 | Drop render tasks, presentation and replay modules, crowd and audio from the referee. Emulate the render scene-switch arm (*0x83BFE9B0 = 3), the four boot acknowledgements and the RenderTrigger. Drive the guest stopwatch from the tick. Reproduce front-end writes to the game sub-state and the ScriptsManager progression that STORYTELLER and PRE_FACEOFF wait on. | Same A1/A5/Phase 3 agreement as the full referee, at lower cores per match | Phase 3, the dependency map in `digest-3.txt` |

## 9. Risks and fallbacks

In plain terms: for each experiment that could fail, what we do instead and what that costs the targets. Phases 0-2 help players whatever these experiments show.

| If this fails | What we do | Effect on targets |
|---|---|---|
| R1/R2/R4/R5 (rollback cannot capture or reproduce state) | Tier C: lockstep everywhere. Regions become the T1 lever. L2 shows how much delay hockey tolerates. | T1 met only at low RTT: ~10-20 ms at a 50 ms budget; more if L2 relaxes it |
| R3 (CPU) | Tier B, or per-PC smaller W (that player's d grows) | T1 up to ~45 ms RTT |
| R6 (render reads sim pages throughout) | Longer render lock; tier B if frame pacing suffers | Feel cost |
| B1 (players prefer lockstep) | Prediction stays opt-in; defaults unchanged | T1 only for opt-in players |
| A4 (null-GPU referee differs from clients) | Fix GPU channels to constants on every copy (D5), or run referees on hosts with a GPU or a software rasterizer | Cost rises; referee delayed |
| A5 (referee disagrees with itself) | Stop authority work; find the thread or allocation-order cause first | T4 rests on determinism alone |
| A1/A2 (observer role) | Phantom slot for non-full team modes; otherwise no referee or spectators for that mode | T3/T4 partial |
| A1-12/A2-12 (observer in a full 12-member lobby) | Full lobbies run unrefereed; Club results come from both clubs' reports | T3/T4 not met for full Club lobbies |
| A3 (cannot load a running match) | Spectators join before puck drop, or through a deeper host-side load path | T3 weakened |
| F2/F3 (milestones not portable, or state not re-derived) | No faceoff resync and no faceoff join. Drift handled by prevention and 7b. Spectators join by fast-forward (S4). | T4 on screen not met; T3 joins slow |
| F1 (milestone not final until the exit record) | Hash and bytes are sent at the referee's restore. In-step copies then wait only for one small datagram: a few ms, about 33 ms when it is lost. Split placement is ruled out. | Short holds at most faceoffs; co-located referees only |
| F4 (hold unsafe, or inputs stop during it) | No hold. A copy whose hash or bytes are missing keeps its own milestone and resyncs at the next faceoff. | A drifted copy may need two faceoffs to heal |
| F5 (forced join fails) | Spectators fast-forward; no C2 | Slow joins; drifted copies can hold a faceoff until dropped |
| S2 (frame injection) | Overlay instead of frames for joins and containment | Joins show an overlay until the first faceoff |
| S4 (k < 4) | Mid-match fallback joins only at intermissions | T3 weakened only if F5 also fails |
| L5 (2-player repeat splits copies) | Multi comm for modes 1 and 6; else stock relay Versus with redundancy (still waits on a late uplink, L4) | T2 partial for Versus |
| L6 (HUT on the relay fails) | HUT stays peer: no referee, no spectators, freezes | T2-T4 not met for HUT until fixed |
| L7 (steering unsafe) | Keep catch-up ticks with a slower drain; relay slack reports | Residual fast-forward |
| Drift cause never found | Faceoff resync caps it; 7b triggers | T4 on screen partial |
| Players reject relay Versus in blind tests | Peer stays default for unranked; ranked must be refereed, so it uses the relay | Unranked Versus keeps freezes |
| G0 not approved | Phase 0A only | No client-side progress |
| G2 / budget (no x86 host) | No referee or in-game spectators. Phases 0-2 still ship. | T3 in-game and T4 not met |
| Referee capacity short | Required modes wait in the queue; others run unrefereed; predicted matches run lockstep | Queue times |
| Referee cost per match above your ceiling (Phase 3) | Referee scope shrinks to ranked matches only | T3/T4 only for ranked matches |
| Relay, provider or regional host crash | Blaze voids the match: no forfeit, no rating change (section 7.6) | A lost match, never a wrongful forfeit |
| Referee crash with the relay alive | Rebuild from the off-host tick log, on this host or another | Authority pauses until the next faceoff |
| Blaze restart or central VM outage | Every match ends and is void; Blaze restarts only when idle or in an announced window | Lost matches during restarts |
| Match server down | Result posts queue on disk and retry | Late results |
| Authority channel forged | Per-client keys, MAC, sequence window and endpoint check, all mandatory | — |
| Relay ports exhausted | Wider ranges, alert, more hosts | — |

## 10. Decisions for the user

These are the only choices the plan cannot make for you. Everything else is settled by the experiments in section 8.1.

1. **Approve the build toolchain (G0).** This covers LLVM, the Vulkan SDK and the ReXGlue SDK build plus codegen from your `default.xex` (~10-15 GB, 1-2 h), and the .NET 8 SDK for the C# servers.
   *Recommendation:* approve, or name a separate build machine. Without it only Phase 0A ships.
2. **Referee hosting.** Use your other server, or rent an x86-64-v3 host.
   *Recommendation:* check your other server first (G2). Use it if it is x86-64-v3 and near most players. Otherwise rent one 16-core host in the main region, about €100-150 a month (section 7.2). The OS follows D7/A4; Windows Server would add licence cost.
3. **Referee scope, budget ceiling, and Versus on the relay.** This covers which modes require a referee, what happens when none is free, and the most you will spend. Requiring a referee for ranked Versus moves it onto the relay, so this decision also settles moving Versus there.
   *Recommendation:*
   - **Scope.** Require a referee for ranked Versus, ranked Team Play, HUT, EASHL Club (once A1-12 and A2-12 pass) and every predicted match. The rest are refereed best-effort.
   - **No free referee.** Required matches wait in the queue rather than play unranked; predicted matches run lockstep.
   - **Ceilings.** Set a monthly hosting budget (see the table in section 7.2) and a ceiling of cores per refereed match, for example 1.5. If Phase 3 measures more, scope shrinks to ranked matches only.
   - **Moving Versus.** Versus moves step by step: unranked, friends, HUT, then ranked. Each step is gated on its blind test and its stall and forfeit metrics. Peer stays a fallback until retirement.
   - **Drop-In.** Decide whether Drop-In stats count as a record. If they do, require a referee there too.
4. **Time box for the rollback probe.**
   *Recommendation:* 12 weeks for R1-R9, D8 and D11, inside a 22-week Phase 1 (one developer). R9, the simulation arena, added about 2 weeks to the earlier 10. If it fails, accept "offline-like only at low ping" and spend on regions.
5. **Referee placement.** Co-located (a 16-core x86 host in every region) or split (cheap relays in each region, referees on 1-2 central x86 hosts; section 7.1).
   *Recommendation:* co-located while there is one region. When a second region is added, go split if F1 allows early sending; that saves a 16-core host per region.
6. **Spectator policy.**
   *Recommendation:* anyone may watch refereed matches. Delay 30 s for ranked and club, 5 s otherwise. Players see who is watching. Only private friend games may disallow spectators.
   Also choose whether to ship frames-first spectating (section 6.1) right after Phase 3, before Phase 4.
   *Recommendation:* yes, if S1, S2 and A3 pass, capped at a few spectators per match until bandwidth is measured. Spectating was the first thing asked for, and this path does not wait on faceoff resync.
7. **Ranked outcome of a drop.** This covers a ranked Versus player who passes the 15 s barrier bound, is kicked, or loses the network; HUT is decision 9. Either that player is treated as a leaver (today's forfeit, with its 30 s check and early-disconnect grace) or the match is a no contest.
   *Recommendation:* leaver rules. The 15 s bound and the new 2-player kick thresholds are far above honest waits (L4 and L10 confirm), and a no-contest rule lets a losing player pull the cable. Server failures are voided separately (section 7.6).
8. **Regions.**
   *Recommendation:* adopt the rule in section 7.1 (20% of match-minutes, 50 ms), with your cost approval for each new region. Also adopt RTT-aware matchmaking (80 ms target before the search widens).
9. **HUT and EASHL leaver outcome.** Neither has one today, because ResultForwarder skips forfeits for both (verified). The options: the leaver loses; no result is recorded; or the referee's score at the leave stands.
   *Recommendation:* treat HUT like Versus: the leaver loses, after the same 30 s check, and server failures are void. In EASHL, CPU replaces leavers and the referee's final score stands; a club with nobody left loses.
10. **What "live spectating on the website" means.**
    - **(a) The 2D rink as planned.** About 2.5 KB/s per viewer before SSE overhead, and 2-4 developer-weeks inside Phase 4.
    - **(b) A 3D web view** driven by referee positions and pose data. About 35-180 KB/s per viewer at 10 Hz, depending on pose detail, and 3-6 developer-months of web-client work. It needs its own 3D models, because serving the game's assets to browsers would redistribute them.
    - **(c) Server-rendered video.** A GPU (or slow software) render of a spectator copy per watched match, after Phase 6, plus a streaming service. Roughly €0.1-1 of GPU time per watched match-hour, plus 3-6 Mbit/s per viewer, and 2-4 developer-months. All of these figures are estimates.

    *Recommendation:* (a) now; revisit (c) after Phase 6 if viewers ask for it.
11. **Spectating unrefereed matches** (option). A fast-forward join (S4) that checks itself against the players' own sync records and is labelled "may drift". It costs no referee, but needs determinism, and joins are slow.
    *Recommendation:* offer it after Phase 6 only if referee capacity leaves many matches unwatchable.
