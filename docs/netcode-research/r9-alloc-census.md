# R9: allocation census for a simulation arena (static)

Static reading of the dumped NHL Legacy image. Nothing was run. Addresses are guest addresses. Builds on digest-3.txt (S1, S2, S10, S11 and the verifier notes) and on d11-job-census.md for the job system. G is the SimulationContext `*0x83C1E89C`; "fw" is the MemoryFramework object. "Live play" means game sub-state 1 (SITCOM GAME_ON). Scratch tools are in `<scratchpad>\re\work\alloc`: cg.py (direct-call reach), icore_scan.py (ICoreAllocator virtual call sites), singletons.py. Verifier scripts are in `<scratchpad>\re\work\r9-alloc-verify`.

## Question

R9: list every allocation and free that can happen from the sim tick during live play, by path and by thread. Say which hold sim state and which hold presentation state. Propose a routing rule for a fixed-address arena and list its exceptions. Estimate how often allocations that outlive a tick happen. Name the function entries a probe build would wrap to count, attribute and redirect them.

## Answer

- Every heap allocation, whatever its entry (sub_82E53E80 and its thunks, ICoreAllocator adapters, the ANT wrapper, the RenderWare hooks), ends in sub_827136F8/sub_827135E8; every free ends in sub_82714390/sub_82713890. Wrapping those four sees all of it.
- No gameplay code calls the CRT heap or the kernel allocators. Pools (FixedAllocator, job and ANT queue pools) hide per-object traffic.
- Live play allocates and frees sim objects constantly, on the sim thread and inside jobs: executor and action swaps, event-history clones, line changes, anim-object swaps, hit reactions, dynamic items, AdaptivePlay recordings, ANT runtime objects.
- Estimate: an allocation outlives its tick every few A ticks, so barrier ticks cannot replace the arena.
- Neither category nor thread separates sim from presentation. Route by scope: match creation, load and teardown steps, and the A-tick updates of AiModule0, AiModule1 and PhysicsModule on the sim thread, plus the jobs those kick. Keep sim categories, deny known presentation sites, free by address. (corrected) The rule also needs the INPUT category and the ContainerLib pool header (X5), and LineChangeHUD must not be denied (#22). The FE bridge's event post (#28) matters only outside live play.

## Findings

### A. Where every allocation ends

1. **One framework object (high).** fw is a static object at 0x83D64220; its pointer is at 0x83D945EC, built by sub_827117B8 through sub_82713BF0.
   - 128 category objects of 0x200 B at fw+0x111C4 (0x83D753E4 + 0x200*i). Each holds an allocator count (+0xC), allocator pointers (+0x10) and per-allocator parameters (+0x38, stride 0x28). (corrected) Its name is at +0x1E0 (high): the dump holds 35 named categories and 19 allocators.
   - (added) The index i is a framework handle, not the sub_82E53E80 enum. The runtime table 0x83BF8DA0 maps enum to handle: UNGROUPED 0→1, AI 1→2, ANIM 2→3, ANT 3→4, EASTL 8→9, FIXEDALLOC 11→12, PHYSICS 17→19, SYSTEM 29→33, INPUT 33→13 (high).
   - 128 ICoreAllocator adapters at fw+0x210+8*i, each {vtable 0x8239CA60, category pointer}.
   - (corrected) Only framework code (0x82711C48-0x82715790) reads 0x83D945EC, but its name lookup 0x82714830 hands allocator objects to 13 outside sites: the boot config sub_82E58418, statistics (sub_82E53F20, sub_82E54118, sub_83356A28), and sub_82E55660, which locks and trims the 'GlobalPP' and 'RenderAux' ppmalloc heaps from the load and unload steps (sub_828AD098, sub_828AD470). None of them allocates or frees a block (high).
2. **Alloc (high).**
   - sub_827136F8(category, size, name, flags, align, offset) tries each allocator in the chain through allocator vfn 0x14. It has six callers.
   - sub_827135E8 is a default-alignment variant. Its only caller is the adapter's three-argument Alloc when flags == 1 (0x82713BCC).
   - sub_82E53E80 maps its category enum through the handle table 0x83BF8DA0, then tail-calls sub_827136F8 through the frameless 0x82714370.
3. **Free (high).**
   - sub_82714390 asks every allocator (list fw+0x211C8, count fw+0x23C9C) whether it owns the block (vfn 0x20), then frees it (vfn 0x1C). A non-null pointer that no allocator owns is reported (sub_82715B20) and trapped (0x82714428).
   - sub_82713890 does the same within one category (vfn 0x10, then 0x1C) and silently ignores an unowned pointer.
   - Both return at once while byte fw+0x23CA0 is set. An arena must take its own pointers before either original runs.
4. **No other way in (high).** Realloc is alloc, copy and free (RW sub_82715940, sub_827159B0). EASTL grows by allocate and deallocate. The framework's remaining functions only handle configuration and statistics (sub_82715768, sub_82714530).

### B. Entry paths

5. **Named alloc (high).** sub_82E53E80(size, category, name, flags, align) has 3872 call sites.
   - 1930 are in the gameplay band 0x83300000-0x835FFFFF: AI 1703, PRESENTATION 98, PHYSICS 73, ANIM 36, FIXEDALLOC 5, SYSTEM 4, NETWORK 4, ANT 3.
   - Before the framework is up, it falls back to CRT malloc.
6. **Frameless thunks into sub_82E53E80 (high).**
   - Allocation thunks:
     - operator new 0x828A0FC0 (UNGROUPED, 388 sites) and new[] 0x828A0FE0 (40);
     - SYSTEM 0x828A3460 (3);
     - EASTL allocate 0x82E56770 (269) and 0x82E55568 (6);
     - the Rubber allocator method 0x828A4E58 (RUBBER; vtable 0x82014E50, created at boot);
     - FixedAllocator growth callbacks 0x82D63EC0 (ContainerLib) and 0x834C49A8 (CollisionEngine).
   - Free thunks: 0x828A3478 (operator delete and destructors, 3053 sites) and EASTL deallocate 0x82E53E10 (3965). Both go to sub_82714390, which also has 53 direct callers.
7. **ICoreAllocator adapters skip sub_82E53E80 (high).**
   - Slots: vfn 4 0x82713BE0 → sub_827136F8; vfn 8 0x82713BC0 → sub_827135E8 or sub_827136F8; vfn 0xC 0x82713BE8 → sub_82713890.
   - Adapters are fetched by name with sub_82714460 (103 sites). A second set at fw+0x610 (vtable 0x8239CA78; sub_82715A20, sub_82715AE0) ends in the same functions.
   - Users in the gameplay band:
     - GameplaySampleDBManager (AI, 0x833151B4);
     - SimEventAdaptor (AI, lazy, 0x83375DE0);
     - ANT init (sub_8332A2D8);
     - the anim manager (sub_8332C3A8, sub_83350278, sub_83357180, sub_83357250);
     - BankLoader (PRESENTATION, sub_834C21D0);
     - the input system (SYSTEM, sub_8360F1E0).
8. **ANT wrapper (high).**
   - Object 0x83AA20F8 (vtable 0x8217E0B8: Alloc-aligned 0x83220148, Alloc 0x83220130, Free 0x83220160) forwards to the ICoreAllocator at 0x83AA20FC. ANT init stores the ANT category adapter there (0x83219230, called at 0x8332A300); sub_8332A3C0 clears it.
   - ANT code takes the wrapper from 0x83219240 (588 sites), or takes the process-wide "current" allocator `*0x83C1A378` through 0x83219298 (863 sites).
   - 34 sites push and pop that global (0x83219250/0x83219288). A few push an object's +0x38 (sub_833547B8, sub_83354918, sub_83357848; which allocator that is was not resolved). (added) ANT sub_8323CF60 (a virtual method) also pushes and pops it inline. The global is process-wide and unlocked. The sim thread pushes it in A ticks (sub_83354100 → sub_8334F930 → sub_8333F120); no direct-call push was found in a job body, so whether two threads race on it is open.
   - Character physics allocates through the wrapper too: sub_830EA960 'RwPhysicsAllocator' and sub_830EC4F8.
   - A register-tracking scan found 1629 ICoreAllocator call sites (about 1587 ANT, 42 adapter). Allocators cached in object fields are not counted.
9. **RenderWare hooks (medium).**
   - sub_82714058/sub_827141F0 are called only from the RW memory-interface fragments 0x82715938, sub_82715940, 0x827159A8 and sub_827159B0.
   - sub_82714918 installs those fragments at boot. Their category text is "RENDERWARE" at 0x83D641E0.
   - (added) "RENDERWARE" is not a configured category. The hooks' lower-bound search over the name-hash table at fw+0 (0x827140D8-0x827141AC) then returns the next entry: handle 17, NETWORK, in this dump. RW blocks therefore appear as NETWORK at sub_827136F8 (high).
   - No gameplay code reaches them by a direct call.
10. **Outside the framework (high).**
    - (corrected) CRT malloc sub_8289F0C0 has 42 callers and RtlAllocateHeap sub_8289C298 has 8; none is in the gameplay band.
    - The tick reaches the CRT heap only through once-only CRT paths: atexit-table growth sub_830772C8 behind function-static guards, and the stdio buffer of the debug print sub_83076D88. (corrected) What prints is the wait helper sub_826FE130: an affinity warning, at most once a second, not a "job is slow" message.
    - No gameplay caller of MmAllocatePhysicalMemoryEx, NtAllocateVirtualMemory, ExAllocatePool* or XamAlloc was found.
11. **Pools hide per-object traffic (high).** The four hooks see only pool growth.
    - EA FixedAllocator: alloc sub_82715FA0, grow sub_82716148. The free list is at +0x10; the core alloc and free callbacks are at +0x14/+0x18.
    - CollisionEngine has a per-match pool at +0x9864, which grows in the physics step (sub_834D5898 → sub_834C49C8).
    - (corrected) The process-wide ContainerLib pool `*0x83BE3900` ('ContainerListNodes') is created at app init (sub_828B0720 → sub_82D63EE0) and freed at app shutdown (sub_82D64008). Its only reader is the CollisionEngine constructor sub_834D54A0 (PhysicsModule constructor, 0x83370678), which gives it to 101 engine containers. Collision container nodes are sim state in a boot-time pool (X5).
    - Job instances come from job-manager free lists (sub_827005B8, sub_827009C8). Module dispatchers use preallocated 16 or 64 KB buffers. ReplayHeap sub-allocates ReplayBuf.
    - ITK query objects come from a lock-free pool (sub_82C1FC28, per d11).

### C. Threads

12. **Jobs (high).**
    - Every job body runs from sub_826FF330, which calls the entry at job+0x18. Every start goes through sub_826FFA00 (d11 finding 1).
    - Workers ('AI jobs af0', 'AIRend jobs af1/af2') and the waiting sim thread (helper sub_82E54990 → sub_826FE130) both run any queued job, FE and render jobs included (d11 finding 4). The job, not the thread, says what the work is.
    - Sim jobs in a live A tick (d11 findings 8-18):
      - SOM 0x83430090 → sub_83353CA0;
      - the matrix op and finish jobs (sub_83239190, 0x83236848);
      - ITK jobs 0x82C2A8E8 and 0x82C33570;
      - rwphysics stages and the '[AP]' and pipeline jobs;
      - AnalysisJobPlayerThinking;
      - GameplaySampleDB queries (body 0x835F84D8);
      - antCmdQueue 0x83241F70 → sub_8323E2D0.
    - Non-sim jobs: UpdateCrowdJob 0x83437118, FEUpdate 0x82E560A0, BipedSaveCmpJob 0x83368240, ReplayPackFrameJob, MemcopyJobs.
13. **Sim thread (high).**
    - It runs the whole pass sub_828ADFD8, including non-sim work around the modules:
      - the FE bridge sub_829978F8: (corrected) 89 reachable allocation sites, 84 of them AI, all behind its event post sub_8330CF18, which only the SimHarness path runs (#28);
      - netcode sub_831489F8 and sub_83145AA0;
      - the audio tick sub_82D8DA38;
      - the per-pass FE update;
      - the Blaze pump.
    - Match objects are also made on this thread:
      - CreateGame sub_82FECBB8 (from FeControl vfn 0x10 sub_829C8410) runs the HockeyGame constructor sub_82E278A8, which allocates the six modules, PhysicsEngine and CollisionEngine.
      - Load step vfn 0x34 sub_828AD428 builds the world (→ sub_828AD098 → sub_828A48A8 → sub_834006B8).
14. **Other threads (medium).**
    - (corrected) The render thread's reach from sub_8361D068 allocates mostly RENDER memory (screenshots, movie encoder, image resolvers). It also allocates EASTL and UNGROUPED blocks through shared library code (for example sub_8361CAE8 → sub_83613518 → sub_82E5BCA0), script-library objects through replay playback (sub_83375228 → sub_83371B28), and CRT memory through printf, atexit and the scene switch. None of these was identified as sim state. Replay playback sub_83367988 has no allocation site.
    - Audio, AssetStream, filesys and input threads hold no sim state.

### D. Live-play allocations that hold sim state (A tick)

15. **Line changes (high for the code; medium that they happen during play).**
    - Paths:
      - AI0's per-tick strategy step: sub_8340A670 → sub_833A91C0 → sub_83409958 → take ice sub_8341EF48 or leave ice sub_8341EFE8;
      - the whistle handler: sub_83326280 → sub_83405DB0 → sub_8341F060, also reached from AI1 puck AI (sub_83504810 → sub_83481038);
      - (added) the milestone restore at faceoffs: sub_83410D90 → sub_83400C70 → sub_83426750, which calls both take and leave ice; and leave ice through sub_83405E48 (callers sub_83311B10, sub_83368D88).
    - sub_8341EC98 first frees the slot's old set (sub_8341EAD0, 7-9 frees). It then allocates, all AI category with flags 0:
      - skater: Checking 0xF0, LoosePuckDeking 0x130, DefensiveAssessment 0x30, DefensiveIntention 0x24, ShotManager 0xB0 (plus ShootMachine 0x50), SkaterLayers 0x150;
      - goalie: GoalierLayers 0x28 (its constructor sub_83350AC8 also allocates ANT objects) and Checking;
      - both: LooseStickManager 0x10, PlayerInteractionManager 0x70.
16. **Executors and actions (high).**
    - One install function, sub_8340CC68 (13 callers), deletes the executor it replaces at brain+0x80. If the current executor has higher priority (vfn 0x10), it deletes the new one at once instead.
    - New objects:
      - PassReceiveExecutor 0x50 (sub_83426DB8, and the Defense variant sub_833A2A80);
      - 0x70 (sub_833A3040) and 0x60 (sub_833218C0);
      - MoveExecutor 0x30 (sub_8342F500);
      - AIOneTimerExecutor 0x70 (sub_83522198, sub_833ED9B0);
      - AIOneTouchPassExecutor 0x2C;
      - BraceForHitExecutor 0x14;
      - OneTimerChopExecutor 0x60 plus OneTimerSimulation 0xF0;
      - RealAI actions of 0x14-0x1C, made only when a player's action type changes (sub_835A6690: Checking, Guarding, IZGuarding, Drop2OneKnee, MovingPoke, RealAIHitting).
    - Humans get theirs through UIN (sub_83527CE0 → sub_83526CA8). AI players get theirs through agent brains (sub_8342DF60 → sub_835A7C08).
17. **Event history (high for the code; medium that every event is recorded).**
    - Each recorded event is cloned through its vtable: 59 'EventHistory' clone methods of 0x24-0x80 B, AI category (for example sub_8330E6B0).
    - sub_833C59D8 appends the clone to the list at `*(G+0x168)`. (corrected) Its direct callers are the record function sub_833CE848 and the NhlEventHistoryUtil method sub_83411598 (vtable 0x82014604, vfn 0x1C), which first deletes every entry (sub_833CE8A8). sub_833CE848 is called from sub_83376B18, from the static listener 0x83C72D70 (installed by sub_838164D8), and from 0x83151818-0x83151F48, code that only a vtable at 0x8216B560 reaches (probably scenario setup, low).
    - Entries stay until the list is cleared (0x833CE898 → sub_833C5880), one is removed (sub_833C5928), or a milestone restore drops entries newer than the restored time (sub_833C5800 from sub_83410D90).
    - Each entry is stamped with the replay frame counter (ReplayModule `*0x83C31E9C` → +0x4430 → +0x40), a presentation value inside sim state.
18. **Anim-object swaps (high).** sub_83354100, called from locomotion (sub_83457C30 → sub_83355E28), installs a PlayerAnimObject, RagdollAnimObject, FighterAnimObject or BenchAnimObject (0xF0, ANIM). It also creates ANT runtime objects through the wrapper (sub_8334F930, sub_835E8900); (corrected) 'mInitTable' (0x10) from sub_835E8900 is AI, not ANT. Triggers are big hits, fights and bench moves (medium, from class names).
19. **Hits, items and agents (high for the code; medium for the triggers).**
    - Each hit allocates HitReactionData_* objects (0xC/0x10; sub_833DB7C8, sub_833DB898, sub_833DBE68) and EASTL nodes (sub_833C56C8).
    - Loose sticks, helmets and gloves each get tRigidBody 0x420, SphereTree, Sphere, tCylinder and sphere arrays (PHYSICS; sub_835EEE98, sub_835EF7E8, sub_834C5088).
    - At each faceoff reset (sub-state 4), sub_835EED10 rebuilds the DynamicItemsManager (0x2980, `*0x83D0BBD8`) and registers it with the replay again.
    - A RealAI agent of 0x580 (GoalieAgent sub_8356B308 and siblings) is created the first time a player needs one.
20. **AdaptivePlay (high for the code; low for the rate).**
    - AI1 sub_8357B190 allocates as it records plays: StartRecordingPlay 0x228 (sub_83576130), AllocateFullPath 0x12C0 (sub_83561838), ReallocateTrimmedPath (sub_835618E8).
    - Magnum::Temp (800,000 B, sub_83571F00) is allocated and freed in one call at STORYTELLER, not in live play.
21. **SOM jobs on workers (medium).**
    - When an animation request is pending at (corrected) anim player+0xD48, sub_83353CA0 → sub_8333CD30 allocates a 0x4C ANT object (0x8333CE3C) and more (sub_82C5E7A8, sub_82C5E9A8). It then releases the old object and clears the request.
    - gDoSetupSOMJob is 1, so several workers run this at once and the order of their allocations depends on scheduling.
    - The 68 functions the antCmdQueue body reaches by direct calls have no allocation site. Its virtual calls are unresolved.
22. **Lazy match singletons (high).** Whichever thread and scope touches each one first decides where it lands.
    - FightContext 0x4C (`*0x83C728D8`, getter sub_833DBB30, 20 callers): callers include the SOM path sub_83333F30 and the B-tick ScriptsManager. Teardown frees it (sub_833C8C48).
    - LineChangeHUD::Singleton 0x114, AI (`*0x83C72948`, getter sub_833C38E8, 66 callers). sub_833CD110 frees it at teardown.
    - (corrected) Despite its name it is not presentation-only. Its users include AI1's UIN code (sub_83527F70, 19 calls, from sub_8340AA80), AI0 (sub_8340A670 → sub_834D52F8), and the reset sub_833901A8, which also forces a line change. Its methods test input-system flags (0x8360DB20 in sub_833BAFE8), read TeamStrategy, GameTeam and GameClock, and call AI code (sub_833DD4E0). Treat it as sim state (medium).

### E. Presentation state reached from the tick

23. **B tick and leaves (high).**
    - PresentationModule (sub_82E51E38) runs the ScriptsManager. That allocates script and timeline objects in the 0x8268-0x8269 library (process-wide globals at 0x83D9408C-0x83D94098), AntFile objects, and streamed banks (sub_834C5B38 → sub_834C2078).
    - The ScriptsManager also reinstalls PlayerAnimObject on bipeds after a script (sub_83354D50 → sub_83354070). That one is sim state. It also reaches the FightContext and LineChangeHUD getters (sub_834D2A00, sub_834D2630).
    - ReplayModule (sub_83371880) allocates ReplaySectionInHeapData and ReplayHighlightSection.
    - AudioModule makes no direct allocation.
    - AI0/AI1 call into presentation: cameras, the HUD singleton, overlay events (sub_83481F10) and audio immediate handlers.
    - The faceoff reset adds replay highlights (ReplayHighlightsOnDisk 0x15840), replay bucket registration (BucketListStorage::Bucket, SYSTEM) and AdaptivePlay disk reads.
24. **Category does not tell sim from presentation (high).**
    - (corrected) ReplayBenchAnimObject is ANIM inside every anim player (digest-3); RW blocks appear as NETWORK (#9).
    - CrowdAnimGlassBangCandidate (crowd job, sub_833503C0) and CrowdAnimManager (G+0x1C0) are ANIM.
    - Sim containers use EASTL, FIXEDALLOC, UNGROUPED and SYSTEM.
    - The ANT category serves gameplay animation, crowd, NIS and character physics alike.

### F. How often allocations outlive a tick (estimates, not measured)

25. **Rates (low).**
    - Executor and action swaps: one each time an on-ice player's action changes, likely several per second with 10-12 players.
    - Event history: one per recorded event, kept for the match. The game defines events such as PassStart, PassComplete, Shot, Save, Check and PuckHitBoards; which ones are recorded is open. Guess 0.5-2 per second of play.
    - Line changes: by hockey norms, 1-3 per minute of live play for both teams. (corrected) A skater taking the ice means 9 allocations of 0x544 B in total (six state machines, ShootMachine, LooseStickManager, PlayerInteractionManager) after the leaver's 7-9 frees; a goalie means 4 plus ANT objects. Two anim-object swaps per swap are likely but not shown.
    - Every hit adds hit reactions and sometimes a ragdoll swap.
    - Dynamic items, fights and AdaptivePlay recordings: a few per period.
    - ANT runtime objects on animation requests: unknown, possibly the biggest source.
    - Together: an allocation that outlives its tick in most seconds of play, likely every few A ticks. (corrected) A 6-8 tick window spans only 3-4 A ticks, so at several per second it would hold one in roughly a third to a half of windows. That is still often enough that G1's alternative branch ("no such allocation in a W-tick window often enough to matter") is unlikely to pass.
    - (added) Faceoff resets add churn of their own: event-history truncation, players reseated by the milestone restore (#15) and the DynamicItemsManager rebuild.

### G. Routing rule and exceptions

26. **Proposed rule R9-v0 (medium).**
    - While a MainGame exists (CreateGame to destruction), an allocation goes to the arena when three conditions hold.
    - 1, scope. One of:
      - on the NHL Sim Thread, inside CreateGame sub_82FECBB8, load step sub_828AD428, teardown step sub_828AD6B8, or NHLController create/destroy sub_8360E0F8;
      - on the NHL Sim Thread, inside Module::Update (sub_83438728) of AiModule0 (vtable 0x8221E198), AiModule1 (0x8221E1BC) or PhysicsModule (0x821ED028);
      - on any thread, inside a job kicked from scope (the job inherits the kicker's scope), unless its entry is FEUpdate 0x82E560A0, UpdateCrowdJob 0x83437118, BipedSaveCmpJob 0x83368240, ReplayPackFrameJob or MemcopyJobs. (corrected) Every job runs under the scope recorded at its kick, on any thread, so any foreign job the waiting sim thread runs (FE, crowd, render, audio) leaves scope, not only denied ones. A dependency release kicks from the thread that finished the last dependency, so scope passes along a chain only if every link is in scope.
      - (added) on the NHL Sim Thread, inside sub_8330CF18, only if sub-state 5 must be captured (#28).
    - 2, category: AI, ANIM, ANT, PHYSICS, EASTL, FIXEDALLOC, UNGROUPED or SYSTEM. RUBBER pending measurement. (corrected) Add INPUT: NHLController (0x64, sub_8360E0F8) is INPUT, so without it the controller scope above never reaches the arena.
    - 3, call site not on the deny list: the replay registration and highlight sites, and AdaptivePlay disk I/O. (corrected) sub_833C38E8 was removed from the list (#22).
    - Frees go by address: any free whose pointer lies in the arena goes to the arena, on any thread, in or out of scope. All others go to the originals.
27. **Exceptions the rule does not settle (medium).**
    - X1. Lazy singletons (#22). Create them in scope at match load so their place is fixed.
    - X2. The ScriptsManager in B ticks writes sim state (#23) and gates SITCOM. Either add its anim-object path (sub_83354D50) to scope, or treat script-driven stoppages as barrier ticks.
    - X3. Some jobs outlive the tick. GameplaySampleDB queries are joined in the next A tick; CollisionReport has no join (d11 findings 14 and 17); ANT queues are joined at the next submit. A capture must first join every sim job still in flight.
    - X4. Allocation order across workers depends on scheduling (#21; crowd ANT allocations interleave, d11 finding 6). The arena is then correct within one copy but not byte-identical between copies. Use per-job sub-arenas or inline the jobs (d11 patch 1).
    - X5. Pools outside the arena carry sim state: the ContainerLib pool, ITK query pool objects, ANT queue pools and the ANT current-allocator global. (corrected) The ContainerLib pool holds CollisionEngine container nodes (#11). Its 0x20-B header is a boot-time block, but under this rule any in-scope growth (FIXEDALLOC through 0x82D63EC0) would land in the arena. A restore would then desync the pool's free list from its chunks. Capture the header with the arena, or give the engine a per-match pool.
    - X6. Presentation bytes sit inside arena objects. Mask them in byte compares: the event-history replay stamp, CrowdAnimManager, ReplayBenchAnimObject in every anim player, and presentation objects made during load.
    - X7. Objects that may outlive the match: AdaptivePlay data, anything the anim manager caches, and Rubber. Reset the arena only once teardown has left it empty. (added) AdaptivePlay plays read from disk at faceoff resets (sub_8341CA80 → sub_8357AD60) are AI data; if the file is per profile, copies differ whatever the arena does (unverified).
    - X8. Heap blocks freed from scope are a rollback hazard, because the free cannot be undone. Count them.
    - (added) X9. Controller re-creation (sub_8360E0F8) is called only from FE code (via sub_8360E9F0), so it runs wherever the FE runs. When GameModeFlags put the FE in the FEUpdate job (d11 finding 5), that is a denied job on a worker (unverified).

### H. Added by verification

28. **The FE bridge can make sim allocations outside the module updates, but not in live play (medium).**
    - The bridge's state machine sub_82996CD8 calls sub_8330CF18 (0x82996E0C) only when its own state is 4, the game sub-state is 5 and its flags +0x16/+0x17 are set (0x82996DC4-0x82996DE8): the SimHarness path. sub_8330CF18 then needs game+0x38 == 5 and a GameClock test (0x8346F6B8). It sets game+0x3C and posts event 0x14 through sub_83481038.
    - That runs on the sim thread outside every module update. It reaches the whistle handler sub_83326280, line changes (sub_8341EC98), Be-A-Pro tasks (sub_834E6B08), FightContext and the HUD singleton: 84 AI allocation sites.
    - Live play (sub-state 1) never takes this path. Add sub_8330CF18 to scope only if sub-state 5 must be captured.

## Hooks for the probe build

All are .pdata function entries (REX_FUNC-hookable) unless marked frameless; src/ already wraps guest functions with REX_EXTERN/REX_FUNC.

| Function | Address | Purpose |
|---|---|---|
| Category alloc | sub_827136F8 | Count all framework allocations. (corrected) (r3 - 0x83D753E4) / 0x200 is the framework handle, not the enum (#1); the name is at r3+0x1E0, and RW blocks read NETWORK. Size in r4, name in r5. Redirect in-scope ones. |
| Category alloc (adapter, flags 1) | sub_827135E8 | As above |
| Owner-search free | sub_82714390 | Send arena pointers to the arena free before the original runs (it traps on unknown pointers). Count foreign frees from scope. |
| Category free | sub_82713890 | Same, for adapter frees (ANT, GameplaySampleDB, SimEventAdaptor) |
| Named alloc | sub_82E53E80 | Attribution: enum category, name string, caller from LR at entry |
| Sim pass | sub_828ADFD8 | Mark the NHL Sim Thread; count passes |
| Game vfn 0x20 | sub_8289FF38 | Match window by lifecycle (game+0x24: 1 load, 2 play, 4 teardown) |
| CreateGame | sub_82FECBB8 | Open the match window. Reset the arena only if it is empty. |
| Load / teardown step | sub_828AD428 / sub_828AD6B8 | Scope; after teardown, list arena blocks still alive |
| Fire mSimTrigger | sub_82E267F8 | One 60 Hz tick; call sub_82FEBF68 first to tell A from B |
| Module::Update | sub_83438728 | Module scope from `*this`: AiModule0 0x8221E198, AiModule1 0x8221E1BC, PhysicsModule 0x821ED028, AudioModule 0x8222F254, PresentationModule 0x820D73B4, ReplayModule 0x821ED49C. Ignore render-thread calls. |
| Job kick | sub_826FFA00 | Record the kicker's scope against the job instance |
| Job invoker | sub_826FF330 | Apply the recorded scope while the entry at job+0x18 runs, saving and restoring it (helper waits nest jobs); log the entry |
| Controller create | sub_8360E0F8 | Sim allocations between ticks (INPUT category) |
| FE event post | sub_8330CF18 | (added) Confirm it never fires in online play (#28) |
| Take / leave ice | sub_8341EF48 / sub_8341EFE8 | Line-change rate (sets: sub_8341EC98 / sub_8341EAD0) |
| Event record | sub_833CE848, sub_833C59D8, sub_833C5800 | Event-history rate, list length, truncation on restore |
| Executor install | sub_8340CC68 | Executor and action swap rate |
| Anim-object swap | sub_83354100 | Swap rate |
| Lazy singletons | sub_833DBB30, sub_833C38E8 | Thread and scope of first use |
| FixedAllocator | sub_82715FA0, sub_82716148 | Pool hits compared with pool growth |
| CRT heap | sub_8289F0C0, sub_8289C298 | Must stay zero in scope, apart from once-only CRT setup |
| Thunks (frameless; only if emitted) | 0x828A0FC0, 0x828A0FE0, 0x82E56770, 0x828A3478, 0x83220148/30/60 | Optional finer attribution. The category hooks already see this traffic. |
| Kernel memory imports (host side) | MmAllocatePhysicalMemoryEx, NtAllocateVirtualMemory, ExAllocatePool* | Must stay zero in scope |

## Open questions for runtime experiments

- **Rates.** Per path and per live A tick, how many allocations outlive the tick? What fraction of ticks has at least one? This settles #25 and G1's alternative branch.
- **Size.** What is the high-water mark of live in-scope bytes over a full match? Known sim state is 2.2-3.5 MB, not counting ANT runtime and containers; reserve 32 MB at first.
- **Completeness.** During ticks, do in-scope threads write to heap blocks outside the arena? Page-protect or write-track the heap. This is the real proof that R9-v0 captures all sim state.
- **Leakage.** Which in-scope allocations are presentation, by category and caller? Which arena blocks survive teardown (X6, X7)?
- **Foreign frees.** How many frees from scope hit non-arena blocks (X8)?
- **Order.** Do allocations from different workers interleave in a tick (X4)? Do two copies have byte-identical arenas at a faceoff?
- **Virtual paths.** Do antCmdQueue, ITK and matrix jobs allocate through calls not resolved here? Do they allocate after the A tick (X3)?
- **Unclear sources.**
  - Which event types are recorded?
  - When are the 354 'ExecutorName' factories (4 B, AI, registered by static initializers at 0x837F-0x8381) called?
  - When do Be-A-Pro tasks (sub_834E6B08) and play configs (sub_833D00F0, 227 sites) run?
  - Do FE natives queue objects that the sim later frees?
  - Can sub-state 5, the SimHarness path (#28), occur online? Does LineChangeHUD state change sim outcomes (#22)?

## Assumptions

- Static only. The image is a title-screen dump, so runtime pointers such as 0x83AA20FC are still empty. (corrected) fw at 0x83D64220 is no longer an assumption: sub_827117B8 returns its argument (0x827119D8) and the dump holds `*0x83D945EC` = 0x83D64220, with the framework already populated.
- Reach follows direct calls and tail branches only; virtual calls are unresolved. The per-path lists are therefore lower bounds. The choke-point claims (#1-#4) do not depend on reach.
- ICoreAllocator slots follow the MSVC layout: vfn 4 is aligned Alloc, vfn 8 is Alloc, vfn 0xC is Free.
- Live play is sub-state 1. Sub-state 4 is read as the faceoff reset, from the AI0 switch and the milestone restore it runs.
- The rates in #25 are hockey norms and guesses, not measurements.
- The recompiler turns a tail branch to a function entry into a call of that entry, so wrapping an entry also catches the thunks that branch to it.

## Verification

Adversarial re-check against the image with ppc.py, the dump's live framework state and the researcher's reach outputs. Static only.

| # | Verdict | Evidence |
|---|---|---|
| 1 | CORRECTED | sub_827117B8 sets vtables 0x8239CA60/0x8239CA78 and returns fw (0x827119D8); names sit at cat+0x1E0 in the dump; 0x82714830 has outside callers (stats, trim) |
| 2 | CONFIRMED | sub_827136F8 walks cat+0x10 through vfn 0x14; six callers reproduced; sub_827135E8 reached only from 0x82713BCC |
| 3 | CONFIRMED | sub_82714390: vfn 0x20 test, vfn 0x1C free, report and trap at 0x82714428; sub_82713890: vfn 0x10 then 0x1C, unowned ignored; both test fw+0x23CA0 |
| 4 | CONFIRMED | RW realloc (sub_82715940, sub_827159B0) is hook alloc, memcpy, sub_82714390; other framework functions are config, stats and lookup |
| 5 | CONFIRMED | 3872 sites (3863 bl, 9 tail b); band split reproduced, plus one each ANT_ASSET, FILESYSTEM, AUDIO; fallback through 0x82714808 to sub_8289F0C0 |
| 6 | CONFIRMED | Each thunk loads its category and branches to sub_82E53E80; site counts reproduced; both free thunks branch to sub_82714390 (53 direct callers) |
| 7 | CONFIRMED | Slots 0x82713BE0/BC0/BE8; vfn 4 passes align, vfn 8 zeroes it (MSVC order holds); sub_82714460 returns fw+0x210+8*handle; band users' names resolved |
| 8 | CONFIRMED | Wrapper slots forward to inner vfn 4/8/0xC; 588/863/34 sites reproduced; inline writer sub_8323CF60 added; what +0x38 holds is unresolved |
| 9 | CONFIRMED | Only the four fragments call the hooks; sub_82E58418 calls sub_82714918("RENDERWARE", SYSTEM); NETWORK result emulated against the dump's hash table |
| 10 | CORRECTED | 42 malloc callers vs 8 RtlAllocateHeap callers; kernel-import callers are CRT, XAM and framework wrappers; sub_826FE130 prints string 0x8239B380, rate-limited by 0x83DA42A0 |
| 11 | CORRECTED | FixedAllocator code confirmed; CE pool grows through sub_834C49C8; `*0x83BE3900` is read only at 0x834D556C in the CE constructor, called at 0x83370678 |
| 12 | CONFIRMED | sub_826FF030 calls sub_826FF330, which calls job+0x18; the rest follows d11 |
| 13 | CORRECTED | Sim-pass callees confirmed; FE bridge reach has 89 allocation sites, 84 AI, all through sub_8330CF18 |
| 14 | CORRECTED | reach_8361D068 lists EASTL, UNGROUPED and CRT sites besides RENDER |
| 15 | CONFIRMED | Paths and sub_8341EC98's skater, goalie and none branches reproduced; restore path added |
| 16 | CONFIRMED | sub_8340CC68 priority test (vfn 0x10) and deleting destructor; 13 callers with the listed sizes; sub_835A6690 skips when the type already matches |
| 17 | CORRECTED | 60 'EventHistory' users = 59 clones + list object sub_83411448; direct callers of sub_833C59D8 corrected; truncation sub_833C5800 from sub_83410D90 |
| 18 | CORRECTED | Allocations confirmed; 'mInitTable' is AI (0x835E8998) |
| 19 | CONFIRMED | Names and sizes at the cited functions; sub_835EED10 (AI0, 0x8340A73C) rebuilds 0x2980 B through sub_835EECB0 |
| 20 | CONFIRMED | 0x228 and 0x12C0 sites reproduced; Magnum::Temp 0xC3500 in sub_83571F00, called from STORYTELLER sub_83328930 |
| 21 | CORRECTED | sub_83353CA0 passes the anim player (it reads +0xD38) to sub_8333CD30; 0x4C ANT allocation at 0x8333CE3C; antCmdQueue reach 68 nodes with no site |
| 22 | CORRECTED | FightContext getter and teardown free confirmed; LineChangeHUD callers include sub_83527F70 (AI1), sub_834D52F8 (AI0) and sub_833901A8 |
| 23 | CONFIRMED | PresentationModule and ReplayModule reach lists reproduced; AudioModule reach has no site |
| 24 | CORRECTED | HUD example replaced; CrowdAnimGlassBangCandidate (ANIM) in the crowd job confirmed |
| 25 | CORRECTED | Skater set sums to 0x544 B; window arithmetic redone; the rates themselves are UNVERIFIABLE statically |
| 26 | CORRECTED | sub_83438728 is vfn 8 of all six module vtables (called by sub_834387A8); NHLController is INPUT (0x8360E1C8); job wording; sub_8330CF18 added |
| 27 | CORRECTED | X2's ContainerLib sentence REMOVED (false, see #11); X5 rewritten; X9 added |
| 28 | CONFIRMED | Added: only reached from 0x82996E0C under FE state 4, sub-state 5 and flags +0x16/+0x17; tests game+0x38 == 5, then calls sub_83481038 with 0x14 |
| Hooks | CORRECTED | Handle formula fixed; FE event post row added; MainGame vtable 0x82014380 slots 0x20/0x34/0x38 re-checked |
| Assumptions | CORRECTED | fw address no longer assumed (dump and constructor agree) |
