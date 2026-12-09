# RinkSide online play on servers: the plan

Status: proposal for approval. Nothing is built. Numbers marked "estimate" are unmeasured. IDs in brackets, such as [R2], are experiments defined in the detailed plan, `documentation/archive/netcode-plan-detail.md` section 8.1. The research behind both documents is in `documentation/archive/netcode-research/`.

## 1. The idea in one paragraph

A server runs every online match. It keeps the clock, decides the order of everyone's button presses, and never waits for a slow player. Beside it runs a copy of the game with no screen, which plays the real match: AI, animation and physics. That copy is the authority. Players' games play the same match from the server's stream of inputs, and they are checked against the server copy all the time. If the faceoff experiments pass, a game that has drifted loads the server copy's checkpoint at the next faceoff, so in matches with a server copy a desync shouldn't outlast a whistle. Results, live scores, the website and spectators all come from the server copy. If the engine allows it (tested first), players' games also predict their own controls so they feel like offline play.

## 2. How this compares with Rocket League

Rocket League's server runs the physics 120 times a second and never waits. Each player's game predicts everything, and the server corrects it continuously. This game can't copy that exactly:
- One gameplay step is fixed at 1/30 s in the game's code. Changing it would mean retuning the whole engine.
- A match isn't just positions. It includes animation and AI state, at least 2 MB spread through memory and full of pointers. A copy can't be rebuilt from positions, and sending the whole state every step is far too much.

So the server sends the inputs instead, a few hundred bytes per step. Every copy computes the same match from them, which is how the game was built.

Like Rocket League, the server is in charge and never waits. Unlike it, corrections happen at faceoffs, not continuously. Correcting during play is a later, conditional step. Players' games predict only if Phase 1 shows the engine allows it.

## 3. What "decompiling the game" means here

- It does not mean rewriting the game's functions by hand. The game's function table lists about 79,000 of them. A hand rewrite would take years and isn't needed.
- RinkSide's recompiler already turns every game function into C++ that builds and runs. That code is generated on each person's PC from their own copy of the game and is never committed. The repo keeps only our hooks, tools and notes.
- What was missing was a map of the simulation. That map is done, from reading the game's code; nothing has been run yet. It found:
  - **Inputs.** Every button and stick input enters the match through one queue, and the game swaps that queue itself when it moves between offline and online. A server-fed copy can be given inputs straight through it. The game then runs exactly as many steps as inputs supplied, and never waits on the network. Line changes, strategy and controller settings arrive separately, and must be passed on too.
  - **No physics-only server.** The puck bounces off the players' bodies, and the animation system positions those bodies every step. Checks and falls run through animation too. So the server copy runs all of the gameplay: AI, animation and physics.
  - **Graphics and sound can't just be switched off.** The game won't start a match, or move through stoppages, without signals from its graphics and presentation side. The first server copy is therefore the normal game with graphics and sound sent nowhere, so those signals still happen. A stripped "simulation only" copy that fakes them is a later, unproven way to cut hosting costs. It happens only if measured costs call for it.

## 4. The pieces

```
 players' PCs                    game host (x86, near players)              central server
+-------------+   inputs     +-----------------------------------+  setup  +--------------+
| player game |------------->| relay: clock, input order,        |<------->| Blaze        |
|             |<-------------|        never waits, logs ticks    |         | (accounts,   |
+-------------+   input      |-----------------------------------|         | matchmaking) |
+-------------+   stream     | server copy of the game:          | results +--------------+
| player game |<------------>|   plays the real match, checks    |-------->| match server |--> website
+-------------+  checkpoints |   everyone, sends checkpoints     |  live   | + website    |
                             |-----------------------------------|  data   +--------------+
                             | spectator feed (delayed)          |
                             +-----------------------------------+
                                     |
                                     v
                              spectators' games
```

| Piece | Where | Job |
|---|---|---|
| Blaze | Central server (exists) | Sign-in, matchmaking, slots, results |
| Match server and website | Central server (exists) | Accounts, live data, website |
| Relay | Game host (exists today inside Blaze) | 30 steps a second; decides the input order; never waits; logs every step |
| Server copy (the "referee" in the detailed plan) | Game host | Plays the match; judges every copy; sends checkpoints, results and live data |
| Spectator feed | Game host | A delayed stream for viewers |

Game hosts must be x86 machines with AVX2-class CPUs, because the game build needs them. The current central server is ARM, so it can't run game copies.

## 5. The targets, honestly

| Target | Where it ends up |
|---|---|
| **T1** Feels like offline play up to ~100 ms ping | **Only with prediction.** Today a press on the relay costs about your ping + 45 ms over offline. Phase 2 makes that about ping + 31-41 ms. Prediction, if Phase 1 says the engine allows it, makes your own controls about 10 ms over offline up to ~100 ms ping on a clean connection, in Versus and HUT first. A reviewer put the odds of the engine allowing it below even. |
| **T2** One player's lag never slows anyone else | **Met during play from Phase 2**, in every mode. At faceoffs and match start, once the time limits ship (Phase 2 or 4), the server waits a bounded time and then moves on: 3 s in team modes, 15 s in Versus/HUT, 15 s at intros and intermissions, 60 s at the start. |
| **T3** Spectators can join any time | **Website:** live scoreboard in Phase 0, a live 2D rink in Phase 4. **In-game:** Phase 6, or earlier through the server copy's replay frames if those experiments pass (decision 6). Matches with a server copy only. |
| **T4** No visible desync | **Results and live data: exact from Phase 4**, in matches with a server copy. **On screen**, from Phase 4 and only if the faceoff experiments pass, a drifted game is wrong at most until the next faceoff. Stretches without a faceoff restore, such as shootouts, may not be covered. Fixing drift during play is a conditional later step. |

## 6. Phases

Every phase ends by updating a status file (done, verified or untested, known bugs, next steps, how to test) and committing it.

**Phase 0: Groundwork.** The server-only part can start now.
- Server fixes:
  - permission checks on game-management requests, which today let any signed-in player remove others;
  - no joining matches already in progress as a player;
  - only participants may report results;
  - result posts that retry.
- Relay: a precise 30-a-second tick, faster loss recovery, and measurements per match (ping, jitter, loss, stalls).
- Website: live connection badges and goal timelines.
- With the build tools: a test build with measurement hooks, and baseline numbers for everything in this plan.
- **Players get:** closed exploits, fewer stalls for players on lossy connections, a steadier tick, and a better website.

**Phase 1: Kill-or-go experiments.** About 18-22 weeks of work for one developer, or about 14 weeks with two people on separate tracks. Before building anything risky, it settles what could sink it:
- **Prediction** (12 weeks at most). Can a match be saved and restored every step, exactly, and fast enough? This includes:
  - **Threads:** running the gameplay on one thread. The game's own switches cover the main parts; the remaining background jobs must be found and handled [D11].
  - **Memory:** giving the simulation its own block of memory, so a step can be saved as one piece [R9].
  - **CPU:** the cost per step. For the full target it needs about 3.4 ms or less on a mid-range PC (estimate). Up to about 6 ms still allows a weaker version that helps up to ~45 ms ping. *Measured 2026-11-04 on a mid-range PC: about 9.5 ms in live play, so both versions fail today. You chose to make the game faster rather than drop prediction, so this track now includes a performance sub-track (see `documentation/archive/status-2026-11-29.md`).*
- **Server copy.** Does a screen-less copy fed the relay's stream stay identical to players' games for whole matches? Can it join as an invisible lobby member? Does having no player on that PC change how it reads the camera, and with it the inputs [A8]?
- **Faceoffs.** Does one copy's checkpoint, loaded into another, keep it in step? Does the random re-seed at every faceoff explain the drift seen today [D10]?
- **Versus and HUT** on the relay.
- **Drift causes:** a maths function, background threads, and settings that differ between PCs.
- **Players get:** nothing yet. The result is a written decision record.

**Phase 2: No more freezes.** The first game update.
- Versus and HUT move from peer-to-peer to the relay, in steps: unranked, friends, HUT, then ranked. Each step is blind-tested against peer play and needs a clean week before the next.
- Players' games send inputs in step with the server's clock. Nobody fast-forwards after someone else's hiccup.
- The determinism fixes found in Phase 1.
- A dead relay voids the match instead of charging someone a forfeit.
- **Players get:** Versus and HUT stop freezing when the other player lags, and no more fast-forwards.

**Phase 3: Server copy in shadow.** Needs an x86 game host.
- A screen-less game copy silently plays every match the hardware allows. It records who drifts, when, and what each match really costs.
- **Players get:** nothing visible yet; this phase produces the measurements Phase 4 needs.

**Phase 4: Server copy in charge.**
- Results, ranked outcomes, live scores and the website rink come only from the server copy.
- At every faceoff, every copy checks its checkpoint against the server's and loads the server's if they differ. This ends today's clock-jump rewinds.
- Messages from the server are signed, so no one can forge a checkpoint.
- **Players get:** trustworthy results, a live 2D rink on the website, and drift fixed at every whistle.

**Phase 5: Prediction for Versus and HUT.** Only if Phase 1 says yes.
- Your own controls respond at once. Other players' moves are guessed and then corrected.
- Blind tests come before it becomes the default.
- **Players get:** offline-like controls up to ~100 ms ping.

**Phase 6: In-game spectating.**
- Press Watch: your game loads the match and shows it with the engine, a little behind live (30 s for ranked and club to stop ghosting, 5 s otherwise). You can join at any time.
- **Players get:** T3 in the game.

**Phase 7: Only if needed.** Prediction in team modes; fixing drift during play; rejoining as a player after a crash; more regions; the stripped "simulation only" server copy to cut hosting costs.

## 7. Cost and effort (estimates)

- **Server copy:** about 0.5-1.5 CPU cores and 1-1.5 GB of RAM per match. One 16-core x86 host fits about 10-30 such matches. A budget dedicated server like that is about €100-150 a month; prices were not re-checked.
- **Relay:** under 1-3% of a core per match.
- **Effort:**
  - Phases 0-4 and 6: about 56-92 developer-weeks for one experienced developer full time.
  - Prediction (Phase 5): another 12-30, and it may not happen.
  - Confidence is low. Multi-PC test matches need volunteers.

## 8. If an experiment fails

| What fails | What happens instead |
|---|---|
| Prediction can't save and restore exactly, or fast enough | Lockstep everywhere. Servers closer to players become the way to cut delay. T1 is met only at low ping. (For speed alone you chose on 2026-11-04 to optimize rather than fall back.) |
| The server copy disagrees with players' games | Find the cause before giving it authority. Results come from players, as today. |
| Checkpoints can't be shared at faceoffs | No faceoff fix. Spectators join by fast-forwarding. On-screen drift stays until its cause is fixed. |
| No x86 host, or no budget | Phases 0-2 still ship. No server copy and no in-game spectating. |

## 9. Decisions for you

Numbers in brackets point to section 10 of the detailed plan.

Needed now:
1. **Build tools** [1]. Approved on 2026-11-04.
   - **Prediction when the CPU is too slow.** Decided on 2026-11-04: keep prediction and make the simulation faster.
2. **Game host** [2]. Your other server's CPU type is unknown. *Recommendation:* check its CPU, cores, RAM and location first. If it has an x86 CPU with AVX2 and sits near most players, use it. Otherwise rent one 16-core x86 host when Phase 3 starts.

Needed by Phase 2 to 4:

3. **Which matches need a server copy** [3]. *Recommendation:* ranked Versus, ranked Team Play, HUT, EASHL Club and every predicted match; the rest when capacity allows. Required matches wait in the queue when no server copy is free. Also set a monthly hosting budget and a ceiling per match, for example 1.5 cores. Decide whether Drop-In stats count as a record.
4. **Time limit for the prediction experiment** [4]. *Recommendation:* 12 weeks, inside Phase 1.
5. **Ranked Versus when a player drops** [7]. *Recommendation:* today's leaver rules (forfeit), not a no-contest, which would let a losing player pull the cable. Server failures are voided.
6. **Spectating** [6]. *Recommendation:*
   - anyone may watch matches that have a server copy, with a 30 s delay for ranked and club and 5 s otherwise;
   - players see who is watching, and private friend games may refuse spectators;
   - an early spectator mode right after Phase 3 that streams the server copy's replay frames, if those experiments pass [S1, S2, A3]. It uses more bandwidth (about 3-8 Mbit/s per viewer, estimate), so it starts with a small cap per match. Stoppages and cut-scenes aren't in the frames, so the picture holds during them.
7. **HUT and EASHL leavers** [9] (neither has a rule today). *Recommendation:* a HUT leaver loses, like Versus. In EASHL the CPU takes over and the server copy's final score stands.
8. **Website spectating** [10]. *Recommendation:* the live 2D rink first, about 2.5 KB/s per viewer. A 3D web view or video costs far more; revisit after Phase 6.

Later: server placement [5], regions [8], and spectating matches without a server copy [11].
