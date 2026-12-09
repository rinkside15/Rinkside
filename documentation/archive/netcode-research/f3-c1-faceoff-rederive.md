# F3 and C1: what a faceoff restore re-derives, and when to hash and send the milestone

Static reverse engineering of the dumped NHL Legacy (Xbox 360) image. Nothing was run. Addresses are guest addresses; `sub_X` is a guest function. Each claim carries a confidence (high / medium / low). This note builds on f1-f2-d10-faceoff.md (F1/F2), digest-1a (checkpoint), digest-3 and a8-camera-gating.md.

Terms used below:
- `mgr` is the MilestoneManager, `*(*(0x83C1E89C)+0x174)`. `G` is the SimulationContext, `*0x83C1E89C`. `AD` is 0x83C87508: tick at +0xA8, gameplay LCG seed at +0xAC.
- `TS[t]` is TeamStrategy `*(0x83C1D26C+4t)`. ACTOR_GLOB is AD+0xD8, 192 B: target on-ice players AD+0xD8[12] and current on-ice players AD+0x138[12].
- X is the barrier-exit record. R is the restore tick: X+1, or X+2 when the team-mode frame skip drops X+1 (f1-f2 claim 6).

## Question

When a copy restores a milestone at a faceoff, which state is re-derived from the milestone, and which carries over from the copy's own past? The areas to cover are positions and velocities, AI state machines, lines on ice, UIN control slots, physics bodies and ANT animation.
- Can a drifted copy keep something wrong after loading a correct milestone?
- When does each in-place patch land relative to the barrier exit? Do all copies apply the same patches in the same order through the input stream?
- When should the referee hash and send, and what must C1 carry?
- Which stoppages pass through a faceoff restore?

## Answer

1. The restore rebuilds nearly all faceoff state: every object's trajectory, tactician, choreo context and anim player are reset, on-ice players are teleported to their spots one A tick later, the puck goes to the dot with spin cleared, per-player state machines are recreated, and the UIN block, physics caches and ITK pair state are reset.
2. (corrected) Carried over from the copy's own past: TS[t]+0x148 (not serialized; it picks the line path only at the restore that opens periods 2, 3 and overtime), stale OnIceSkater slot indices (player+0x1F8/+0x1FC; the referee keeps slot 0, which position 0's player is also given), event history older than the take, and match setup outside the milestone. A drifted copy can keep the first two wrong after loading a correct milestone.
3. (corrected) Human pad commands patch in stream order on every copy, unless a8's per-copy UIN skips apply. CPU-coach patches (strategy bytes only) follow AD+0xA8, which stalls in script sub-state 2, and human goalie pulls and timeouts act from the FE update, so those land on per-copy ticks. Injury patches never run online.
4. The referee should hash and send at its own sub_83426430 entry on R. C1 carries the used bytes, mgr+0xC, TS[0..1]+0x148, a section-name hash and a setup digest; clients hold before R and write it at their own sub_83426430 entry with mgr+0x10 = 0.
5. (corrected) Goals, penalties and penalty shots, period ends (the period advances inside the restore; no new take follows), overtime, fights (after POSTFIGHT) and each shootout attempt pass through SYNCHING and a restore; a stoppage that ends the game does not.

## Findings

### What the restore rebuilds

1. **Order on R.** sub_8341C8C8 deserializes (0x8341C93C), calls the whistle with −1 if the restored AD+0xC9 is 0 (0x8341C954), resets the puck (vfn 0x24, 0x8341C96C), takes the warm-up, 0:00 and shootout branches (0x8341C9AC-0x8341CA6C) and then calls SynchFrameData sub_83410D90. SynchFrameData runs, in order: ITK entity reset sub_83343308; dynamic items sub_835EED70; the object reset sub_83400C70; ITK world reset 0x8332A440; sample DB sub_834F1448; physics sub_8336AF48; UIN block reset (0x8340AF38 → sub_8340ACD0); event-history prune sub_833C5800; G+0x1A8 sub_835C2B60, adaptive play sub_83575F18 and G+0x1B8 sub_83477178; SITCOM = FACEOFF (0x8330CB70); UIN slots sub_835288C8; the 41 PlayerAI (sub_8330DED8); the lock table sub_83560AA8; (added) the 0x54-byte clear of 0x83C60FB0 (0x83410EA8); penalty-shot setup sub_833C2240 when AD+0x1B8 is set (0x83410EB8); lines (0x83410F18-0x83411080); on-ice setup sub_834096A0; (added) a 10-entry table reset 0x835841D0 and the UIN slot re-apply sub_8351BBD8 (0x83411090-0x83411094, again at 0x834110B8); faceoff-controller partial reset sub_833C6278; replay sync 0x82D60260; sync recording on.

   Steps gated on GameModeFlags+5 (0x83AC5F65, game types 0xF/0x16/0x17) all run in a normal online game. High.
2. **Positions and velocities are rebuilt.** sub_83400C70 calls vfn 0x20 on all 46 objects at 0x83C1D318 and on the puck (0x83400CA4-0x83400CE0). For players this is sub_83506448 → sub_834FADE8 (skater vtable 0x82271C10, goalie 0x8223F648). It:
   - resets the trajectory through vfn 1 (CSkelTrajectory sub_83598A28 → sub_8358C5C8), which zeroes position, previous position, velocity, acceleration (the vectors at +0x30..+0x70) and the headings;
   - resets the tactician +0x58, the object at +0x84, the choreo context +0x5C and the anim player +0x50;
   - sets control slot +0x22C = -1.

   On the next A tick, faceoff phase 1 (sub_833DEAE0 with AD+0x48 == 1) teleports each player in TS[t]+0x1A8[0..6]. sub_833CFFF8 computes the spot and heading, and sub_8358C840 sets both position copies and zeroes both velocity copies. Goalies with +0x1B0 ∈ {1,2} are skipped, but sub_834096A0 has already set the on-ice players' +0x1B0 to 0.

   The spots come from the faceoff controller AD+0xC..+0x4B, which is serialized (one 64-byte raw field, table 0x83AC8E00). Its phase AD+0x48 is 0 at every take, because sub_833B7730 clears it when each faceoff finishes (0x833B7774, from sub_833DBA28). Phase 1 does not teleport bench players. High. (added) Nothing in the restore resets the phase (sub_833C6278 leaves +0x3C), so this rests on every take falling after a finished faceoff (low risk, not traced for whistles during FACEOFF). Phase 1 of a normal faceoff also re-runs sub_834096A0 (0x833DED08) and clears TS+0x124/+0x148 (sub_83486FD0, 0x833DED10) before teleporting.
3. **The puck is rebuilt.**
   - vfn 0x24 (sub_834EC430) clears the AI fields (0x834EC3A0) and resets the CPuckTrajectory.
   - vfn 0x20 (sub_834EC478) puts the puck at the faceoff dot computed from AD+0xC (0x833B7AD8/0x833B7A78), with zero velocity (0x834EC520).
   - sub_83362488 sets the rigid body's orientation to identity (0x834D12A8 with 0x83C41FA0), zeroes its angular velocity (sub_834CB990) and copies its current state into all three state buffers (sub_834D1ED8). It also zeroes the sub-step count.
   - The vpuck path (150 vectors) is cleared (0x8336AFB8-0x8336AFE4).

   Spin and orientation, which live only in the tRigidBody (digest-3 P7), therefore do not survive a restore. High.
4. **ANT animation is rebuilt.** sub_833532A0 runs from vfn 0x20 under the replay lock. It:
   - allocates a fresh PlayerAnimObject (a BenchAnimObject for the coaches) and swaps it in with sub_8334F930, which creates new ANT runtime objects;
   - resets the GamepadHandler +0xD50 (sub_82D0D408);
   - clears the pose buffer +0xE00 and the blend fields;
   - resets the ANT objects at +0x1CB0/+0x1CB4/+0x1CB8 in place;
   - restamps with AD+0xA8 (0x8335359C).

   sub_833C6278 then zeroes anim +0x1B7C/+0x1B80 on 41 objects. For ITK, sub_83343308 runs only when gPhysicsEnable (0x83CB6A20) and gBoards (0x83CB7F60) are both set. It re-registers three ITK entities held by the anim matrix: the two nets, and one more that is probably the boards. 0x8332A440 calls NhlSportsWorld (*0x83BB8288, vtable 0x82022B88) vfn 0x50 = sub_8292CAB8, which zeroes the counters at +0xA30, resets the pair-state matrix at +0xA24 to 8 and calls further reset routines. Not traced: per-character ragdoll bodies inside the ITK world, and the internals of the ANT objects reset in place. Medium.
5. **Physics.** sub_8336AF48:
   - flushes the CollisionEngine pair cache (0x834CB388 → sub_834CA9B0). Digest-3 thought only teardown flushed it;
   - re-poses the 44 biped proxies from the cleared anim pose, with previous pose = current (sub_83360150);
   - resets the net cloth flags (0x83360668);
   - resets the puck body as in claim 3.

   Not reset: the engine step counter +0x17264, the collision counter +0x9888 (only +0x98A0/+0x98A4 are zeroed) and the IceSurface. High on the code; low that the counters matter.
6. **AI state machines.**
   - sub_83426750 (0x83400C94) frees every OnIceSkater slot's per-player objects (sub_8341EAD0) and clears each slot's owner (+0x7C).
   - sub_834096A0 then releases AD+0x138[i] and takes a slot for AD+0xD8[i] for each of the 12 positions (0x834098B8/0x834098C8). (corrected) A player who takes a slot gets new CheckingStateMachine, ShotManager and sibling objects (sub_8341EC98); claim 10 covers the players who do not.
   - sub_8339D908 → sub_833901A8 resets each TeamStrategy's runtime fields and the LineChangeHUD per-team command counters (sub_833BAEC0, 0x83390268-0x8339027C).
   - sub_8330DED8 partly resets the 41 PlayerAI; +0x34..+0x48 are kept.
   - The sample DB, the analysis manager (G+0x1A8), the lock table and the dynamic items are reset.
   - The adaptive-play holder is reset at selected fields in +0x9178..+0x91C2 (sub_83575F18).

   (corrected) Digest-1a said the restore leaves the holder fields that a desync resets on the checker only. That is mostly wrong: the checker's reset sub_8357AD60 begins by calling the same sub_83575F18 (0x8357AD84). What only the checker gets is the rest of sub_8357AD60: +0x919D, +0x91C8, +0x91CC, +0x91D0 and its further calls (not traced). Medium.
7. **Lines on ice.** (corrected) The serialized inputs are TS[t]+0x28/+0x29 (current lines) and ACTOR_GLOB. "Clock started" below is 0x8330D680 → sub_83480A88: clock seconds AD+0x1AA < period length sub_83475D50(AD+0x1B0) (1200 s; 300 s for some overtimes).
   - Clock started (every mid-period faceoff): per team, the line executor sub_833DCAE8 with the saved lines (0x83410FA4 → 0x83410FF4). TS+0x148 is not read, and ACTOR_GLOB is not cleared.
   - Clock at full length with AD+0x1B0 ≥ 1 and GameModeFlags+0xF set (0x83410EBC-0x83410EE8): 0x83405DB0 clears ACTOR_GLOB and runs sub_8341F060 (0x83410F20). Then TS[t]+0x148 != 0 picks the executor, otherwise ChangeToStartingLineups sub_83393688 (0x83410FB4). In practice this is the restore that opens periods 2, 3 and overtime (claim 16). With AD+0x1B0 = 0 (opening faceoff) it is always ChangeToStartingLineups (0x83410FB0).
   - Gates: sub_8335ED20(0) true (needs IFeApi vfn 0x50 > 0; assumed not online) skips the rebuild when ACTOR_GLOB was not cleared (0x83410EF8), and so does GameModeFlags+0x16 (0x83410F0C).
   - Writers of +0x148: the human line commands 0/1 (0x833DD7E4) and the UIN line-HUD path sub_833DA558 (0x833DA80C, when TS+0x124 = 0), both only while the clock is stopped; TeamStrategy init sub_8339D408 (0x8339D608) and faceoff phase 1 (sub_83486FD0, 0x834870BC) clear it.
   - The TeamStrategy descriptor table (0x83ABC800, built by sub_833821E8) serializes +0x149 but not +0x148, and sub_833901A8 does not reset it.

   Line composition comes from the GameTeam records, which mirror the FE roster store every tick (digest-3 T10). High (code).
8. **UIN control slots.**
   - sub_8340ACD0 resets the whole block at 0x83C85EE0: the head words, 0x1C4 B at +0x74, the 12 slots from a template, and +0xB6C..+0xBC0.
   - sub_835288C8 releases and rebuilds the slots from the lineups: team, lock type and locked player. A goalie lock picks player 0x13, or 0x12 if 0x13's +0x1B0 is 0.
   - vfn 0x20 sets every player's +0x22C to -1.
   - Controlled players are reassigned by sub_83527D48 when AD+0xC8 is set, and in faceoff phase 1 (0x83528DC8).

   The NHLController records and the +0x58 heading are untouched, but they come from the stream. High.

### What a drifted copy can keep

9. **TS[t]+0x148.** (corrected) It matters only at the restore that opens periods 2, 3 and overtime (claim 7). Suppose a human line command was processed during that intermission on one copy and not on another, for example because a8's per-copy UIN skip dropped it. The two copies then take different line paths, even with byte-identical milestones, and put different players on the ice. The CPU coach (commands 6/7 only, 0x83393C10-0x83393C34) and the goalie pull sub_833DCFD8 never write it. C1 should carry both bytes. High (code); low-medium that it differs in practice.
10. **Stale slot indices.**
    - sub_83426750 marks the slots free but leaves each player's +0x1F8 (slot index) and +0x1FC (cached slot pointer).
    - The proper release, sub_8341F060, runs later (via sub_833901A8 at 0x83390254, and via 0x83405DB0). It finds no owners and clears nothing.
    - sub_834096A0 then releases each player by its stale index (sub_8341EFE8). One position can free the slot that an earlier position just took, and two players end up sharing one slot's state machines.
    - The referee's index is stale in the same way, because sub_8341EF48 at 0x83426798 only retakes a slot when the index is -1.
    - (added) The referee takes slot 0 at load (0x8289FA2C → 0x83405DB0 → sub_8341F060 → sub_8341EF48) and at game start (sub_8339D408 → sub_833901A8), before the players. From the first restore on, the first on-ice position is handed slot 0 too, so on every copy the referee shares slot 0 with that player.
    - (added) At the period-opening restore 0x83405DB0 has cleared AD+0x138, so nothing is released, and a target whose index is stale is not retaken (0x8341EF6C): it keeps a slot whose objects sub_83426750 freed until phase 1 on R+1. Phase 1 re-runs sub_834096A0 (0x833DED08) by the same rules, so an alias persists through it.
    - (added) A slot model run through these rules (scratch, not in the repo) gives position order, plus the referee alias, after any history of one-for-one changes. Two players alias only after the order was permuted during play, for example by a release and a later take in sub_83409958 (0x83409B54, 0x83409FE0) around a goalie pull or penalty.

    The resulting mapping is a function of slot history, not of the milestone. In-step copies share that history; a copy that drifted through a different line-change sequence keeps a different mapping. Medium (code); low on the gameplay effect (the +0x1FC offset has about 550 readers in the gameplay band, not attributed; sub_83382018 is one, at every whistle).
11. **Event history.** sub_833C5800 drops entries whose gameplay-tick stamp (+0x14, written at 0x833C5A74) is newer than the restored AD+0xA8. Older entries, from before the take, are the copy's own. Their readers were not traced. Low.
12. **Other leftovers.**
    - LineChangeHUD pending bytes +0xDC/+0xDD and its wall-clock stamps +0x10C/+0x110;
    - PlayerAI +0x34..+0x48;
    - the physics counters;
    - per-thread CRT rand and the main RNG;
    - heap layout (every restore allocates about 44 anim objects).

    Match setup is never re-derived: GameTeam beyond the 120 B, lineups, ControllerSettings, GameModeFlags. C1 can only detect a mismatch there. Separately, the FACEOFF cut-in camera gates UIN per copy for the first 75-89 A ticks (a8, Answer). Medium/low.

### Patches between the take and R

13. **Sources and gates.** sub_8330CB90 is false only in FACEOFF, GAME_ON, GOOF_OFF, PREFIGHT, FIGHT and the practice/tutorial goof-offs. "Clock stopped" is 0x8346F700: AD+0xC9, or 0x83C85EE0+0x42 ∈ {1,2}.

| Source | Writes into `*(mgr+4)` | Gate | Same tick on all copies? |
|---|---|---|---|
| Human strategy (UIN sub_83527F70 → sub_833DD4E0 cmds 2-7; sub_833CDA68) | GameTeamGlobal 0x8340C288 (0x833DD9FC, 0x833CDBB0) | sub_8330CB90 | Yes, pad record (high) |
| Human line change (cmds 0/1 → sub_833DCAE8 → sub_833DC6A8/sub_833DC858) | TS +0x28/+0x29 and ACTOR_GLOB via sub_834110D8; (added) live TS+0x148 | clock stopped, have-last | Yes, unless a8's UIN skip; consensus flag 0x200000/0x400000 rides the stream (medium-high) |
| UIN faceoff option (sub_8338EAF8 → sub_83381D18) | TS+0xCC via 0x834111E0 | have-last | Yes (medium) |
| CPU coach (sub_833A62E0 → sub_83393970; helper sub_8338FE78) | (corrected) GameTeamGlobal only: strategy bytes +0xB0/+0xB1 via commands 6/7 and the helper | executor: sub_8330CB90; helper: clock stopped (0x8338FF8C) | No: fires when AD+0xA8 is a multiple of a tunable and enough ticks have passed since AD+0x34 (0x833A65C8-0x833A662C); AD+0xA8 advances only in sub-state 1. (added) The gate is re-tested on every A tick of sub-states 0-2, so a copy stalled in sub-state 2 at a multiple can fire again; the helper's cooldown TS+0x10C = 3 is decremented in AI1 (sub_83402C60) (medium) |
| CPU goalie pull (sub_8338F030 → sub_83413FB0 → sub_833DCFD8) | GameState via 0x8340C248 (0x833DD2A4), plus line patches | clock stopped | Sim state each A tick; likely yes (low) |
| Human goalie pull (FE sub_829EC6A0, flags 0x400/0x800) | same | same | No, FE timing (medium) |
| Timeout (FE sub_829EC898, flags 0x1000/0x2000 → sub_8337BC50) | player +0x168/+0x16C via sub_83411160 | (corrected) none: sub_83411160/sub_834EA128 test neither have-last nor the clock | No, FE timing (medium) |
| (added) Sim line changes after the take: goalie-swap test sub_83400010 at STORYTELLER exit (0x83328C00), sub_83315EE8 at POSTFIGHT enter (0x83326930) | lines via sub_833DCAE8 → sub_834110D8 | clock stopped | Same content when in step; the STORYTELLER exit record can vary per copy (medium) |
| Injury (sub_833CB2A0) | GameDynamicStats and 12 player fields (sub_834111A0) | game sub-state 3 and not online (0x833CB444, 0x833CB464) | Never online (high) |
| Per-object vfn 0x10 (0x8335E840; vtables 0x821ED154 and 0x8220C194, the latter in fight.cpp) | one block | not traced | Not traced |

14. **Timing against the barrier exit.**
    - On X's A tick, AI0 runs the CPU coach (sub_833A91C0, 0x8340A974) before SITCOM (0x8340A978), so a coach patch on X still sees SYNCHING.
    - SITCOM then enters FACEOFF. AI1's human strategy commands on X still change the live GameTeam but no longer patch the milestone. Whether the change outlives the restore depends on the GameTeam mirror to the FE roster store (digest-3 T10); either way every copy does the same.
    - Line and goalie patches depend on the stopped clock, not on SITCOM. They continue through X and past R until GAME_ON enter clears AD+0xC9 (a8 finding 4). (corrected) TS+0xCC and timeout patches test no clock at all: TS+0xCC needs only have-last (0x834111E0), and every whistle rewrites it into the previous stoppage's milestone (0x83326598 → sub_83386B50 → sub_83382018). After R all of these only matter to later restores of the same milestone (desync rewinds).
    - On R, AI0 submits the FEUpdate job (0x8340A87C) before the milestone driver (0x8340A8B0), so a FE goalie pull or timeout can run concurrently with the deserialize.

    SynchFrameData also re-patches the strategy blocks itself (f1-f2 claim 11). (added) Since the executor runs at every mid-period restore (claim 7) and sub_833DC6A8 patches whenever the restored clock is stopped (0x833DC82C-0x833DC844), this is probably the common case, not a rare one (medium). High on the order; medium that the FE race happens.
15. **FE timing.**
    - Both FE barriers act once the flag has left every slot. The stream fixes the record on which that happens, but not the tick on which a copy acts.
    - The FE update runs as a job inside sub-state-1 A ticks, or inline at pass start under the 33 ms wall-clock rule (digest-3 T23).
    - A goalie pull also swaps players on the ice live, so it is a drift source during play as well.
    - The FE update reaches sub_829EC6A0 and sub_829EC898 through sub_829EECD8 (from sub_829AE160).

    Medium.

### Stoppage map

16. **Which stoppages restore.**
    - FACEOFF is entered only through SITCOM_Resynch sub_8330C920 (0x8330C97C). It is called from the SYNCHING barrier (0x8330D324) and from the 2-player rewind UIN_CheckForResync (0x83512970). FACEOFF enter always requests the restore (0x8331E914). High.
    - **Goals, penalties, icing/offside-type whistles.** These go to GOOF_OFF (0x833265DC), take at GOOF_OFF end (0x8332714C), then STORYTELLER → PRE_FACEOFF → SYNCHING → restore. Reasons 0x14/0x15 take at the whistle and go straight to PRE_FACEOFF (0x833265F4). High.
    - **Penalty shot.** Reason 4 sets AD+0x1B8 (0x83326584), which is serialized. The restored faceoff then takes the special branches: sub_833C2240 in SynchFrameData, and sub_833BDE18 in phase 1. The naming is inferred. Medium.
    - **Period ends and overtime.** The clock hits 0:00 and the normal path above runs; the take holds the 0:00 clock, because GOOF_OFF end sets SitcomData+0x24 bit 0x40000000 (0x83327134-0x8332713C), which stops STORYTELLER's live advance (0x83328994-0x833289C4). The restore's 0:00 branch advances the period (sub_8339B0C8 → 0x833FB558, 0x8341CA50), resets the clock to full length (sub_83480A40, 0x8339B200) and runs sub_833274E0. sub_833FB500 caps AD+0x1B0 at 3 for overtime (0x833FB534). (corrected) sub_833274E0 requests no take: it reaches sub_83327428 (TeamStrategy init, starting lineups, the sub_83326018 take) only when AD+0x1B0 = 0 (0x83327528-0x83327534), which is false after the advance. The 0:00 milestone stays LastMilestone until the next whistle, and a rewind re-derives the same period from it. Medium-high.
    - **Correction to f1-f2 claim 2.** Period phase 3 (0x83326604-0x83326744, InitialMilestone retaken) is the exit from the warm-up game (AD+0x1B0 = 0xEE; "WarmupExitConditionsMet", "ExitWarmupGame" in sub_8331DFE8), not a normal period change. Medium.
    - **Shootout.**
      - Period phase 2 sets AD+0x1B0 = 0xFF, either at the whistle (0x83326568) or in the restore's 0:00 branch (0x8341CA1C).
      - Every later whistle except reason 2 is forced to reason 5 (0x833262A0-0x833262B4; the same test, sub_83403848, also covers the warm-up game and a penalty shot). Either way it runs GOOF_OFF → take → SYNCHING → restore.
      - The restore takes the shootout branch (sub_833C2170), and so does the faceoff controller (sub_833B7618 → sub_833C4000 in phase 1, sub_833CDC10 in phase 5).
      - sub_8331DED0 decides the result, and sub_8331F4B8 posts EndShootout.

      So each attempt passes a restore. Medium.
    - **Fights.** PREFIGHT (0x83326814) → FIGHT → POSTFIGHT enter takes (0x8332692C) → STORYTELLER → SYNCHING → restore. High.
    - **Game over.** Period phase 0 covers a decided regulation or overtime, an overtime goal and a decided shootout. It goes to GOOF_OFF with no take (0x83326748), then STORYTELLER → DONE (0x83328BAC). No restore. High.
    - **Game start and rematch.** At game start, sub_83326018 takes and enters PRE_GAME (0x833261D4/0x833261E8), and the opening faceoff restores. A rematch restores directly in AI0 sub-state 4 (0x8340A738) and then goes through SYNCHING again. High.

### C1

17. **When to hash and send.**
    - The referee hashes `*(mgr+4)` at its own sub_83426430 entry on R, before the restore-count swap (0x8342645C), and sends then. It records the length in its take hook.
    - Anything earlier is too early: line and goalie patches land through X's AI1, and FE actions can land at the pass start before R or concurrently with R's driver.
    - Clients hold at the tick boundary where 0x83C60F01 == 1 (f1-f2 claim 7). At their own sub_83426430 entry they write the bytes into the current `*(mgr+4)`, set mgr+0xC and TS[t]+0x148, and set mgr+0x10 = 0.

    This costs one referee-to-client hop during a stoppage. Medium-high.
18. **C1 contents.**
    - the key: faceoff ordinal, the stream index of X, and mgr+0xC (which is also the sync-record game time);
    - the used length and the archive bytes (about 19.8 KB) as they stand at the referee's R entry;
    - TS[0]+0x148 and TS[1]+0x148 (read only at a period-opening restore, but two bytes are cheap);
    - the section-name hash (f1-f2 claim 12);
    - a setup digest of the GameTeam records ((corrected) 2 × 0x9678 at `*0x83C1D610` + t × 0x9678, as SynchFrameData and sub_833DD4E0 index them), the lineups (game data +0x68/+0x6C, 2 × 0x124, not re-checked) and GameModeFlags (0x83AC5F60..+0x2F). A mismatch here cannot be fixed by C1 and should be reported;
    - optionally, a post-faceoff check digest: AD+0x138[12], the +0x1F8 of the 40 players and (added) the referee (0x83C1D318[40]), and the on-ice trajectories after phase 1.

    No main-RNG or CRT-rand state is needed. High that these are required; medium that they are sufficient.

## Hooks or design for the build

Hooks use `REX_FUNC` / `__imp__` as in src/online/sync_vote.cpp. "Index" is the consumed-record count (pop in sub_8360E988).

| Function | Where | Purpose |
|---|---|---|
| sub_83426430 | entry | Referee: hash, capture and send C1. Client: verify the digests, then write the bytes, mgr+0xC, mgr+0x10 = 0 and TS[t]+0x148. Log local vs C1 hash. |
| sub_83410CC0 | after | Record the take length (cursor − buffer), the index, AD+0xA8 and the game sub-state. |
| sub_82E28AC0, sub_82E289F0 | entry | Log every patch with LR, SITCOM state, sub-state, AD+0xA8 and index. |
| sub_83410D90 | after | Digest AD+0x138, +0x1F8/+0x1FC for the 40 players, slot owners (0x83C1D124[15] → +0x7C), TS +0x28/+0x29/+0x148 and the UIN slots at 0x83C86230. |
| sub_83426750 | after | Design option, all copies, once the probe confirms aliasing: (corrected) clear +0x1F8 to −1 and +0x1FC to 0 on 0x83C1D318[0..40] (the 40 players and the referee; only they take slots), then call sub_8341EF48(referee). The referee then gets slot 0 and positions 0..11 get slots 1..12 (checked in the slot model), so the mapping becomes a function of the milestone. |
| sub_829EC6A0, sub_829EC898 | replace call site | Design: run both FE barriers from a fixed sim point (AI0, before the driver) on every copy, and never on R. Probe: log the index of each action. |
| sub_833A62E0 → sub_83393970 | entry | Log CPU-coach firings with AD+0xA8 and sub-state. |
| sub_83408670 | entry | Log AD+0xA8 and the game sub-state on each A tick from the whistle to R. |
| sub_833DEAE0 | entry/after | Log the faceoff phase each A tick; after phase 1, hash the on-ice trajectories (obj+0x20 → +0x30..+0x6F). |

## Open questions for runtime

1. Do in-step copies' archives match at sub_83426430 entry? If not, which patch (LR) differs?
2. Is TS+0x148 equal across copies at the period-opening restores, and which line path does each take there?
3. After SynchFrameData and after phase 1, do two players share a +0x1FC? Does the referee share slot 0 with the first on-ice player? Does a drifted copy's mapping differ from the referee's after a C1 load?
4. Does any copy spend A ticks in sub-state 2 between the whistle and the take? If so, AD+0xA8 in the milestone differs per copy, and only C1 aligns it.
5. Do FE goalie pulls and timeouts land on different ticks on different copies, and ever on R?
6. After phase 1, are on-ice positions bit-identical across copies, and for how long after a C1 load?
7. Does each shootout attempt produce exactly one SYNCHING exit and one restore?
8. Does any gameplay code read event-history entries older than the take, or the PlayerAI fields left at +0x34..+0x48?

## Assumptions

- This is a static reading of the title-screen dump. Runtime values (sub-states, flags, lengths) are inferred from code.
- Virtual calls were traced only where a vtable was resolved: tPuck 0x8227092C, tSkater 0x82271C10, tGoalie 0x8223F648, tReferee 0x82271BA8, CSkelTrajectory 0x822974A0, CPuckTrajectory 0x8229746C, NhlSportsWorld 0x82022B88.
- VMX128 stores were decoded by hand from their encodings, for example sub_8358C840 writing the position at +0x30/+0x40 and zero at +0x50/+0x60.
- Several names are inferred from use and strings, not symbols: the field meanings (+0x1AC/+0x1B0 player status, AD+0x1B8 penalty shot, AD+0x1B0 values 3/0xEE/0xFF), whistle reason 4 as a penalty shot, "faceoff controller" for AD+0xC..+0x4B, and the boards entity in sub_83343308.
- The setting is an online normal game: GameModeFlags+5 = 0, +0xF = 1 and +0x10 = 1.
- The FE update's job/inline behaviour and the sub-state 2 script windows are taken from digest-3 and were not re-traced here.
- (verifier) The slot findings in claim 10 come from a model of sub_8341EF48, sub_8341EFE8, sub_8341F060, sub_83426750 and sub_834096A0 as read, run over invented histories, not from the game. AD+0x1AA is read as clock seconds, from sub_83475D50 returning 20 × 60 or 5 × 60. Descriptor tables are filled at runtime; their contents were decoded from the builders sub_83403410 (AD) and sub_833821E8 (TeamStrategy).

## Verification

Adversarial re-check against the image with the helper (static only). Verdicts apply to the claim as it now stands; "(corrected)" and "(added)" mark changed text above.

| # | Verdict | Evidence |
|---|---|---|
| Answer | CORRECTED | Items 2, 3 and 5 follow claims 7, 9, 10, 13 and 16. |
| 1 | CORRECTED | Call order 0x83410DB4-0x834110C8 confirmed. Missing steps added: whistle(−1) at 0x8341C954, the warm-up test 0x833FBB58, the 0x83C60FB0 clear, 0x835841D0 and sub_8351BBD8. |
| 2 | CONFIRMED | Skater vfn 0x20 sub_8350D5A8 and goalie 0x8348CF38 → sub_83506448 → sub_834FADE8 (trajectory vfn 1 at 0x834FAE34, anim at 0x834FAE3C); +0x22C byte set to −1 at 0x83506474; sub_8358C5C8 stores the zero vector 0x83CDB940 at +0x30..+0x70; phase 1 0x833DECD4, teleport loop 0x833DED8C-0x833DEE04; AD+0xC is a 0x40-byte entry in sub_83403410. Added: phase not reset by the restore. |
| 3 | CONFIRMED | Puck vtable vfn 0x20 = sub_834EC478 (dot from 0x833B7AD8/0x833B7A78, set at 0x834EC520), vfn 0x24 = sub_834EC430; sub_83362488 calls sub_834CB990, 0x834D12A8, sub_834D1ED8; 0x96 path vectors cleared at 0x8336AFB8. |
| 4 | CONFIRMED | sub_833532A0 allocates PlayerAnimObject/BenchAnimObject (0x83353458/0x8335348C), swaps at 0x833534D8, sub_82D0D408 at 0x83353524, AD+0xA8 at 0x8335359C; sub_833C6278 zeroes +0x1B7C/+0x1B80 on 41 objects (0x833C62D8). ITK internals not re-traced. |
| 5 | CONFIRMED | sub_8336AF48: 0x834CB388 on +0x4E0, 44 × sub_83360150, 2 × 0x83360668, sub_83362488. |
| 6 | CORRECTED | sub_83426750 at 0x83426768-0x83426798; sub_833901A8 calls sub_8341F060 (0x83390254) and sub_833BAEC0 (0x83390270/0x8339027C); sub_8330DCB0 leaves +0x34..+0x48. "Every on-ice player" narrowed; sub_8357AD60 calls sub_83575F18 first (0x8357AD84). |
| 7 | CORRECTED | The clock test was inverted: 0x83410EC4 and 0x83410FA4 branch on 0x8330D680 (AD+0x1AA < period length), so the ACTOR_GLOB clear and the TS+0x148 read happen only when the clock is at full length. Added writer 0x833DA80C and gates 0x83410EF8/0x83410F0C; sub_833821E8 lists +0x149, not +0x148. |
| 8 | CONFIRMED | 0x8340AF38 is a branch to sub_8340ACD0; player 0x13 or 0x12 at 0x83528968-0x83528984; sub_83527D48 at 0x835289DC; 0x83528DC8 at 0x833DED18. |
| 9 | CORRECTED | The only +0x148 stores in the gameplay band are 0x833DD7E4, 0x833DA80C, 0x8339D608 and 0x834870BC. The coach passes only commands 6/7 (0x83393C10/0x83393C24); sub_833DCFD8 has no such store. Scope narrowed to period-opening restores. |
| 10 | CONFIRMED | sub_8341EF48 takes only when +0x1F8 = −1 (0x8341EF6C); sub_83426750 never touches +0x1F8; sub_834096A0 releases by the stale index (0x834098B8). Added: the referee alias, the period-opening case, and the phase-1 rerun (slot model). |
| 11 | CONFIRMED | sub_833C5800 pops from the list head while +0x14 > AD+0xA8 (0x833C5818-0x833C5820); stamp written at 0x833C5A74. |
| 12 | CONFIRMED | sub_833BAEC0 leaves HUD +0xDC/+0xDD (written at 0x833DD588) and +0x10C/+0x110 (0x833DD63C). |
| 13 | CORRECTED | sub_8330CB90 and 0x8346F700 confirmed. The coach writes +0xB0/+0xB1 only (0x8338FF24/0x8338FF58, commands 6/7); the timeout path has no have-last test; the STORYTELLER-exit line path was added. |
| 14 | CORRECTED | 0x8340A974 before 0x8340A978, and FEUpdate (0x8340A87C) before the driver (0x8340A8B0), confirmed. TS+0xCC is gated by have-last only (0x834111E0). Added: the in-restore line re-patch is likely routine (0x833DC82C-0x833DC844). |
| 15 | CONFIRMED | sub_829EC6A0 arms when every slot has the flag (0x829EC744), acts once no slot has it (0x829EC778), then 0x833FB860 branches to sub_833DCFD8; chain sub_829AE160 → sub_829EECD8 (0x829EECEC/0x829EECF4). |
| 16 | CORRECTED | Only 0x8330C97C moves SITCOM to 3 (census of sub_8330C890 calls; SynchFrameData writes 3 directly). Whistle paths 0x833265DC/0x833265F4/0x83326814/0x83326748 and phase 3 = warm-up exit (0x8331E174) confirmed. "Fresh take on R+1" removed (0x83327528). |
| 17 | CONFIRMED | sub_83426430 counts mgr+0x10 (0x8342645C-0x83426468) and may swap before sub_8341C8C8 (0x834264A8); the timer comes from mgr+0xC (0x8341C920). The FE race applies to the referee too (medium). |
| 18 | CORRECTED | GameTeam is indexed without +4 (0x83410F5C-0x83410F6C, 0x833DD6D4-0x833DD6E8); the referee was added to the check digest; the lineup offsets are UNVERIFIABLE here (not re-checked). |
