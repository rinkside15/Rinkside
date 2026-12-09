# D11: job census for one sim pass (static)

Static reading of the dumped NHL Legacy image. Nothing was run. Addresses are guest addresses. `jm` is the NhlJobManager (`*0x83BF91A0`, the same object as the service `*0x83B6DDFC`, both set in `sub_82E58870`). A tick and B tick are as in digest-3: A runs Audio, AI0, AI1 and Physics; B runs Presentation and Replay.

## Question

Which EA::Jobs or SimpleJob submissions can run during one sim pass (`sub_828ADFD8`) in live play? For each: the submitter and job entry, the tunable that inlines it, where it is joined, whether it writes sim state, and whether its result can depend on worker scheduling. Then: the smallest set of pokes and patches that puts every sim-state write on the sim thread in a fixed order, and what still needs a job manager.

## Answer

- About 16 job kinds can start inside a live pass (findings 5-19). No SimpleJob runs there. Every job, on any scheduler, is started through one kick function, `sub_826FFA00`.
- (corrected) Every sim job uses jm's main scheduler (`jm+0x30`). Only two EA::Jobs schedulers exist in the image (`sub_826FDDA8` has two callers, both in `sub_82E56E28`), and the sports-world `world+4` is the ANT scheduler pointer passed in at world creation (finding 14). Medium-high.
- (corrected) The three tunables do not make the tick single-threaded. With gDoEvalImmediate = 1 the inline evaluator still creates a barrier job per op on the scheduler it is given, and the ops send their own jobs through the global ANT scheduler `*0x83AA20F0`. So rig-op command queues, ITK update and query jobs and the Physics Update chain still fork (finding 10).
- Crowd, analysis, GameplaySampleDB, ITK update, rwphysics and pipeline jobs have no tunable at all.
- GameplaySampleDB queries outlive the A tick: they are joined in the next A tick and they write CPU-AI results. CollisionReport has no join that could be found. BipedSaveCmpJob and ReplayPackFrameJob span into B ticks (presentation only). (corrected) Crowd command queues do not outlive AI0 (finding 6).
- Patch 1: when `sub_826FFA00` is called on the sim thread, run the job at once. EA::Jobs already has this synchronous mode (scheduler byte `impl+0xFA1`); this build never turns it on.
- Patch 2: stop AI0 from switching the FE update to job mode (jm vfn 0x2C(1) at 0x8340A878). After patches 1 and 2, every sim write happens on the sim thread in submission order.
- The EA::Jobs scheduler object and API must stay, as a synchronous executor. Worker threads are needed only for render, audio and match-load work.

## Findings

### How jobs run here

1. **One kick for every job (high).** The EA::Jobs API in this build:
   - Create without starting: `sub_826FDE40`, `sub_826FDEB8`; child jobs `sub_826FEB40`.
   - Create and start: `sub_826FDFC0`, `sub_826FDF30`; child jobs `sub_826FEAA0`.
   - Start a created job: `0x826FD710`. Release a held count: `0x826FD180`.
   - Add a dependency: `sub_826FDB68` → `sub_826FDBC8`. Completion action: `sub_826FD9F0`. Continue-as: `sub_826FEBB8`.
   - ForEach: `sub_82857C78`, then `sub_82857D48`. Spin wait: `sub_826FD840`.
   - (added) Sleeping wait: `sub_826FD720` → `sub_826FFF58` ('[JobManager] SleepOn Semaphore'). The ANT queue join `sub_8321D7B0` takes this path (0x8321D804) because the scheduler byte `impl+0xFA0` (config byte +4) is 0. EacGfx `sub_82E2D060` and CrowdCullingJob `sub_83676758` use it too.

   Every start, dependency release and continuation ends in `sub_826FFA00`. It is the only code that pushes onto a run queue: the affinity-filtered priority queue through `sub_826FFA78`, (corrected) and two unfiltered lock-free LIFO lists (`impl+0x280`, `impl+0x400`; push 0x827009A8 with link `job+0x28`) through `sub_82700238`. Both have one caller each. The job's flags (`job+0x1C`, set in `sub_826FF248`) choose the queue: affinity ≠ 0x3F or priority < 0x80 go to the priority queue.
2. **A synchronous mode exists but is off (high).**
   - `sub_826FFA00` runs the job at once on the calling thread when byte `impl+0xFA1` of the scheduler is set (0x826FFA0C).
   - The continuation re-run (`sub_826FF030`, 0x826FF1D4) and the child add (`sub_826FEAA0`, 0x826FEB08) check the same byte. When it is clear, both call `sub_826FFA00`.
   - Only the scheduler constructor writes the byte, copying config byte +5 (0x826FF5C8). The default config sets that byte to 0 (0x82700068), and `sub_82E56E28` never changes it.
   - Job pools grow when empty (`sub_82700C20` → `sub_82700AE0`), so nested synchronous jobs cannot run out of contexts (medium). The context and job pools register no empty-pool callback (0x826FF534, 0x826FF484), so they grow at once.
3. **Schedulers and threads (high).**
   - `sub_82E56E28` builds two schedulers (`sub_826FDDA8`, 0x1080 B each). (added) These are the only two in the image: `sub_826FDDA8` and the impl constructor `sub_826FF410` have no other callers.
   - Main, at `jm+0x30`, has three threads: 'AI jobs af0', 'AIRend jobs af1' and 'AIRend jobs af2', with masks 1, 2 and 4.
   - The second, at `jm+0x50`, has 'JobManager 4 Audio' (mask 0x3F).
   - jm vfn 0x38 (0x82E635E8) returns `jm+0x30`. Every jm submit method calls it: vfn 0x18 `sub_82E54840`, vfn 0x24 `sub_82E54918`, vfn 0x30 FEUpdate.
   - The ANT scheduler `*0x83AA20F0` is set to the same pointer (digest-3 D9).
4. **The sim thread helps, and can pick up foreign jobs (medium).**
   - Waits that pass helper 0x82E54990 call `sub_826FE130(jm+0x30, 0x10)`. These are the crowd, matrix, SOM and analysis waits.
   - Each call runs one ready job (`sub_826FEC78`): from the priority queue if the job's affinity has bit 0x10, otherwise any job on the LIFO lists, unfiltered (0x826FECB8-0x826FECE4). (corrected: LIFO, not FIFO)
   - The anim, crowd and FE descriptors use affinity 0x1F, which includes 0x10. So the FE update or a render job can run on the sim thread in the middle of AI1.
   - Any CRT `rand` call inside such a job advances the sim thread's own rand state. The SITCOM pick (0x83325FE8) draws from that state.

### Census of one live pass

5. **FEUpdate (high).**
   - Submit: AI0 clears flag 0x83BF91A4 every A tick (jm vfn 0x2C(0), 0x8340A6B8). In sub-state 1 it sets the flag again if GameModeFlags +3, +0xF or +0x11 is set (0x8340A878).
   - jm vfn 0x30 `sub_82E56108` (0x8340A88C) then adds 'FEUpdate', but only when the flag is set. Descriptor at jm+4: entry 0x82E560A0 → `*0x83BF8C90`, priority 0, affinity 0x1F.
   - Tunable: none.
   - Join: AI1 jm vfn 0x34 (0x8340AAD0 → 0x82E54748), a wait with no helper. It is skipped when game+0x38 == 5.
   - Sim writes: yes; the FE writes game-flow requests (digest-3).
   - Scheduling risk: yes. It runs against the rest of AI0 and all of AI1, and per finding 4 it can run on the sim thread.
6. **UpdateCrowdJob (medium).**
   - Submit: `sub_833A4430` in AI0 (jm vfn 0x18 at 0x833A44A0). Descriptor 0x83AD07D8, handle 0x83AD07F8, entry 0x83437118 → `sub_83430138`.
   - FACEOFF enter `sub_8331E8A8` calls `sub_833A4430` as well (0x8331E940, when byte 0x83C22D5C is set). (corrected) When the transition happens inside AI0's state update (0x8340A978; for example SYNCHING → FACEOFF at 0x8330D364), the AI0 kick at 0x8340A980 follows in the same tick and overwrites the handle, so the first job is never waited. Transitions from elsewhere were not traced, but any second kick before a join loses one handle the same way (medium).
   - The matrix build binds `sub_834300E8`, a third kick of the same job, as an ANT callback (0x83351658). Whether any op calls it is unproven.
   - The job runs a nested crowd matrix (`sub_8332B7D8` → `sub_83239190`, handle 0x83AD0804).
   - Join: `sub_834301A8` at the end of AI0, with the helper.
   - (corrected) Crowd finalize (`sub_833358F0` → `sub_8332E338`) builds one command-queue chain per crowd group with `sub_8332C498`. Each chain is an 'NHL_CQ' queue created without starting, followed by an 'NHL_ROL' queue (`sub_8332A4D0`) that depends on it (`sub_826FD9F0`). It starts each chain (0x8332E518), then waits on every chain's last job before returning (0x8332E558, no helper). This runs only when `*0x83C2B04C` is 1 or 2. So no crowd queue outlives AI0.
   - Sim writes: no; it writes CrowdAnimManager (G+0x1C0). Its ANT allocations interleave with sim allocations.
7. **MoveEverythingBenchJob (high: no submit; medium: callback route).**
   - The descriptor (0x83AD07AC, entry 0x83458688 → `sub_83437038` on bench list 0x83C91530) is registered in `sub_83465780`. No other code refers to the descriptor or its entry.
   - The body runs instead as an ANT callback bound in `sub_83465840` (0x83465948), next to the MoveEverythingPlayers callback (0x83458678 → `sub_83436F40`, list 0x83C91514).
   - These callbacks move skaters from animation, so they write sim state, inside matrix jobs.
8. **RunSetupForSceneOpMatrixJob (medium).**
   - Submit: `sub_83457C30`, when gDoSetupSOMJob (record 0x83C93BEC; default byte 0x83C93C08 and live byte 0x83C93C09, both 1) is set.
   - It creates a barrier job (jm vfn 0x24, 0x83458228), then creates and starts one job per eligible skater and makes the barrier depend on it (jm vfn 0x18 at 0x834582E8, `sub_826FDB68` at 0x834582FC). Descriptor 0x83AD078C: priority 0, affinity 0x1F, entry 0x83430090 → `sub_83353CA0` (anim player). (corrected) Its float argument is the constant 2.0 at 0x82014268 (.rdata), not 1/30.
   - Join: barrier release (0x83458318), then a wait with the helper (0x83458330). The inline fallback is at 0x83458374.
   - Sim writes: yes. Per-skater writes look disjoint. Lazy FightContext creation can draw the gameplay LCG (digest-3 P15), and that draw order depends on scheduling.
9. **KickMatrix (medium).**
   - `sub_83457C30` evaluates the SceneOpMatrix in two stages per A tick: row 0 (0x83458000), then rows 1 to N-1 (0x8345858C).
   - Both go through `sub_83239190` with priority 1 online (0xFF offline) and affinity 0x1F. Each stage ends in a helper wait (0x83458030, 0x834585BC).
   - `sub_83239190` creates a finish job (entry 0x83236848) and op jobs (`sub_83222508`), and chains each entity group's cells by dependency.
   - gDoEvalImmediate (record 0x83C92E84; bytes 0x83C92EA0 and 0x83C92EA1, both 0) selects `sub_832366B0` instead (0x83457F84, 0x834584FC).
   - gEnableNewInputSystem (0x83CBA908) gates only stage 0.
   - Sim writes: yes (animation, root motion, ITK, ragdoll). Rows are ordered. Groups within one row run in parallel and look disjoint; the shared ITK world, ANT allocator and queue pools are the exposure.
10. **gDoEvalImmediate is not single-threaded (high for the mechanism, medium for the list).**
    - (corrected) The inline evaluator `sub_832366B0` gets the ANT scheduler (`sub_83218B80`, 0x83457F60) and passes it to `sub_832223C0` as its scheduler argument. For ops with byte +0x49 set, that function creates a barrier job with no entry on it (0x83222470), holds it while the op runs, and releases it (0x832224CC). op+0x14 (0x832223F0) receives the SceneOpScheduleScratchPad from `sub_83222710`, not the scheduler.
    - Ops fork their own work through the global ANT scheduler: command-queue sends go to `sub_83243D80` on `*0x83AA20F0` whatever the evaluator passed.
    - Op bodies store per-cell job handles in cell slots (0x8321A1A8). The evaluator waits on them after each op, with no helper (`sub_8321A230`, 0x8321A2A8), and on each op's barrier at stage end (0x83236830).
    - Per-cell job creators (every caller of 0x8321A1A8):
      - RolSceneOp 'antCtrlAndRigOp' (`sub_82CEAF60`, 0x82CEB178);
      - (corrected) the ITK update op (`sub_82C33B48`, finding 11), ITK Query Dispatch (`sub_82C335A0`, finding 12) and CollisionWorldUpdate (`sub_82C2F808`);
      - ExpressionSceneOp (`sub_82C691C8`);
      - the GameState ops (`sub_82CEFEE0`, `sub_82CF0060`);
      - Physics Update (`sub_83105088`).
11. **ITK_UpdateJob (medium).**
    - Created without starting by `sub_82C03C70` (0x82C03CD4; descriptor 0x83BE0074, entry 0x82C2A8E8). It is slot 0x50 of the collision-world vtables 0x822EE9C8, 0x822EEAF8 and 0x822EEBC8.
    - (corrected) Submitter: the ITK update op. `sub_82C34110` (slot 0x34 of vtable 0x82097658) splits the characters into op+0x60 chunks and calls `sub_82C33B48` per chunk. That function calls world vfn 0x50 and starts the job at once (0x82C33DE8). If the chunk has no world, it creates and starts the job directly (0x82C33E5C). With no scheduler it runs inline (world vfn 0x54, or `sub_82C20700` per record).
    - The scheduler, priority and affinity come from the op (op+0x64, +0x74, +0x78).
    - Tunable: none.
    - (corrected) Join: the handle goes into the op's cell slots (0x82C33EC8), so the stage joins it. `sub_82C2F808` (CollisionWorldUpdate) joins something else: the handle returned by the collision world's own vfn 0x2C. It creates one follow-up job (entry 0x82C2F800 → `sub_82C2F770`) that depends on that handle (0x82C2FB68, 0x82C2FB7C) and puts it in every cell slot (0x82C2FBA0). With no pending handle it runs `sub_82C2F770` inline.
    - Sim writes: yes (per-character ITK state). (corrected) Each job walks its chunk in array order (loop at 0x82C2A908). Chunks can run in parallel unless the op's chunk count is 1 (an asset value).
12. **ITK Query Dispatch (low-medium).**
    - (corrected) Submitted (created and started) only by `sub_82C335A0` (0x82C3366C); with no scheduler it runs `sub_82C33470` inline. The site 0x82C33E5C in `sub_82C33B48` is ITK_UpdateJob (finding 11). Descriptor 0x83BE0094, entry 0x82C33570. Handles go to cell slots (0x82C3369C).
    - Jobs take pooled cache objects from a lock-free LIFO (`sub_82C1FC28`) and send ANT command queues (`sub_832481D8`) that are joined only on the next submit.
    - Which pooled object a query gets depends on run order. That matters only if state carries over between uses, which is unverified.
13. **rwphysics Simulation and ContactGen graphs (medium-low).**
    - The world step `sub_8264F598` builds a fixed stage graph in `sub_82655518`: BeginUpdate, CompileContacts/Drives/Joints, ResolvePenetration, Solve, DynamicUpdate, EndUpdate, using child and continue-as jobs. The ContactGen graph is made at world construction (`sub_8264DFB0`).
    - Join: through the pipeline chain (finding 14), or a plain wait in the sub-step path (0x8264FC6C).
    - In 0x8263-0x8266 the only atomic read-modify-write is job counters and generic mutex code.
    - Sim writes: yes (character bodies, ragdoll). Each stage is a barrier, and writes within a stage are assumed disjoint.
14. **PreparePipeline, ResetPipeline, CollisionReport (medium).**
    - `sub_8293E690` (NhlSportsWorld, vtable 0x82022B88) runs when the world scheduler `world+4` is set:
      - PreparePipeline (0x8293E7CC, `sub_8293E590`), which the rwphysics graph depends on;
      - ResetPipeline after the graph (0x8293E878, `sub_8292C860`);
      - if gCollisionUpdateJob (record 0x83BC4388; bytes 0x83BC43A4 and 0x83BC43A5, both 1) is set, CollisionReport after Reset (0x8293E900, `sub_8292C770` → ITK reporter `sub_82C3C3C8`).
    - Without a world scheduler, all of these run inline (0x8293E938).
    - (added) `world+4` is the ANT scheduler. `sub_82C271B0` passes `sub_83218B80()` (`*0x83AA20F0` = `jm+0x30`) to the world asset's vfn 0xC (0x82C27224-0x82C27238). For the NhlSportsWorld asset (vtable 0x8201CB68) that slot is `sub_82939E88`, which hands it to `sub_82939840`. The base constructor `sub_8264DFB0` then stores it at `world+4` (0x8264DFC8). Medium-high; the probe should still log it.
    - (added) The chain handle returned to the caller ends at Reset. CollisionReport depends on Reset (0x8293E930) but sits off the chain; only its handle is saved (0x8293E910).
    - The Physics Update op (`sub_83104CD0`, 0x83104EF0) calls it, starts the chain (0x8310516C), and puts the chain's last handle, which depends on Reset, into its cells (0x83105194).
    - The CollisionReport handle is copied into the op instance (0x83104F04). No join for it was found, so CollisionReport can run on while AI1 and Physics continue.
15. **Character physics (medium-low).**
    - `sub_83104CD0` also creates '[AP] CollFilter', '[AP] ApplyBallFriction', '[AP] PreSim' and '[AP] PostSim' jobs around the world step, on the ANT scheduler (0x83104DD8).
    - PhysicsTOIManager (`sub_831018C0`) forks and joins inside its own op: create at 0x83101C50, wait at 0x83101C80.
    - All of these are chained by dependencies, and all write sim state.
16. **AnalysisJobPlayerThinking (high for the switch, low-medium risk).**
    - Every gAnalysisUpdateFrequency ticks: AI0 `sub_833A4430` → `sub_835CA4B8` → 'Objective Analysis' vfn 8 (`sub_835CBE90`, double-buffered by flipping +0xE0).
    - `sub_835CBB08` adds one job per team player, up to 7 (jm vfn 0x18 at 0x835CBBCC). Each job has its own 0x16E0-byte slot; all are joined by a helper wait (0x835CBC30).
    - (added) Descriptor 0x83AFC1E4 (getter 0x835D6E40): its entry 0x835E7690 and priority 0 are set at runtime in `sub_835C9C30` (0x835CA058, 0x835CA060); affinity stays 0x3F. The entry uses a 0x5EA0-byte stack frame.
    - Byte 0x83AF2F58 is 1 in the image and has no writer. Setting it to 0 runs `sub_835D7968` inline instead (0x835CBCF4). (added) It gates only this fan-out; the forks below ignore it.
    - The same item also forks and joins in `sub_835CAAE0` (wait 0x835CAD28) and `sub_835E7990` (wait 0x835E85CC). 'DeviationPotentialAnalysis' (`sub_835BD388`) runs one job beside inline work (wait 0x835BD76C).
    - Sim writes: yes (team AI). Job slots look disjoint.
17. **GameplaySampleDB queries cross the tick boundary (medium-high).**
    - Kick: AI code requests a query through db vfn 0x3C. One site is the AI1 tail `sub_834F1568` (0x83458664) → `sub_83573460` (0x835735A8) and its siblings; another is AdaptivePlay (0x8357B55C).
    - The chain continues `sub_835F39C8` → `sub_835F38F8` → `sub_835F2848`: a ForEach of count 1 (one job, `sub_82857D88`) with body 0x835F84D8, on scheduler db+0x364. That field comes from jm vfn 0x38 via `sub_834F1200` (medium).
    - The handle is stored at item+0x80 (0x835F39B4).
    - Join: the next A tick, in AI0 `sub_834F1630` (0x8340A970) → `sub_835F3FD0` → `sub_835F3A88`, a wait with no helper (0x835F3AE4). This is the only join path, and all five tables are enabled (.rdata 0x8226CF28). The results are consumed after it.
    - Tunable: none.
    - Sim writes: yes, the item's 0x300-byte result block at item+0x100, which CPU AI reads.
    - The job copies its input block (db+0x80) when it starts, not when it is kicked. If that block changes in between, the result depends on timing (unverified).
18. **ANT command queues (medium).**
    - `sub_83243D80` adds a job on `*0x83AA20F0`, or runs `sub_8323E2D0` inline when that pointer is 0. Before submitting it joins the queue's previous job (`sub_8321D7B0`, a sleeping semaphore wait in this build; finding 1). Option byte 6 creates the job without starting it (0x83243E78).
    - Queues sent inside the matrix are joined by the stage. Presentation prop and NIS queues (`sub_8346B510`, `sub_83456640`, `sub_83343790`) are waited for at once. (corrected) Crowd queues are also waited for at once, in `sub_8332E338` (finding 6).
    - Zeroing `*0x83AA20F0` is unsafe: `sub_82C2F808` creates jobs with it unchecked whenever a handle is pending.
19. **Replay jobs (high; presentation only).**
    - BipedSaveCmpJob (descriptor replay+0x4460, entry 0x83368240, set up in `sub_83374920`): kicked at the end of the AI1 post-update (`sub_8336EF00` → `sub_8335D1A8`), joined in the B-tick record (`sub_8336D470` → `sub_8335D208`, 0x8335D238).
    - ReplayPackFrameJob (`sub_8335D258`): kicked in the B tick, joined at the next record (0x82D63A10).
    - MemcopyJobs (`sub_82E54EA0`) also run during the record.
    - They read sim memory and write only replay buffers.
20. **Not in the live pass (medium).**
    - SimpleJob tasks (AudioPostJob `sub_828A0C78`, IonUpdate `sub_828A0E40`, anim.cba and other loaders) are referenced only from the load-task tables at 0x82014A00-0x82014AA0. (added) Their singletons are reached through getters such as `sub_828AA930`. The FE update `sub_8299B4A8` calls that getter every pass and reads the IonUpdate state (0x8299B518); no SimpleJob start was found in the pass.
    - The puck PhysicsModule submits nothing.
    - Render-thread jobs (EacGfx `sub_82E2D060`, TileToLinear, CrowdCullingJob `sub_83676758`, Linearizer `sub_836213E0`) share the main workers but write no sim state. So do the EAAudioCore mix jobs (`sub_825D2B08`).

### Corrections to digest-3

21. **Not every job is joined by the end of the A tick.** Digest-3 says all in-tick joins finish by then. GameplaySampleDB queries are joined one A tick later (finding 17). (corrected) A capture at the pair boundary sees them not yet joined (high); whether the job is still running then depends on timing. CollisionReport has no join that could be found (finding 14, medium).
22. **SOM descriptor and gDoEvalImmediate.** The SOM descriptor uses affinity 0x1F and priority 0, not 0x3F (0x83465808-0x83465818). gDoEvalImmediate = 1 still forks per-cell jobs (finding 10). High.
23. **MoveEverythingBenchJob.** Confirmed never submitted; its body runs as a matrix callback (finding 7). digest-3's "the whole evaluation is skipped" by gEnableNewInputSystem holds only for stage 0. Medium.

### Minimal fix and what still needs a job manager

24. **Patch 1: synchronous jobs on the sim thread (medium).**
    - Hook `sub_826FFA00`. On the sim thread, do what the built-in synchronous path does: get a context (`sub_826FFB50`), run the job (`sub_826FF030`), release the context (`sub_826FFBA8`). On other threads, call the original.
    - With the byte clear, the other two synchronous checks also call `sub_826FFA00`, so one hook covers starts, releases, continuations, child jobs and ForEach.
    - Jobs then run on the sim thread, depth-first in submission order. Waits find them already done, and the helper never runs. This removes the cross-tick cases in findings 14 and 17.
    - Global alternative: write 1 to `*(jm+0x30)+0xFA1`. That also forces render jobs onto the render thread one at a time. It is untested and could deadlock if a render job waits for work the render thread does later.
    - (added) Hook coverage: the release paths reach the kick through tail branches (`b` at 0x826FD1CC, 0x826FD6C8 and 0x826FD71C, which are outside .pdata). The probe must confirm the recompiled code sends these through the hooked symbol.
    - (added) Recursion: a finishing job releases its dependents inline (`sub_826FE778` → `sub_826FD068` → 0x826FD688 → kick). Under patch 1, stack depth therefore grows with the length of the dependency chain, on top of job frames such as the analysis entry's 0x5EA0 bytes.
    - (added) Nested jobs share the sim thread's ANT per-thread context (TLS slot `*0x83C1A360`, `sub_83238390`). ANT's own inline fallback in `sub_83243D80` suggests it tolerates this; not proven for every op.
    - (added) Scope: load steps also run on the sim thread, so their kicks would turn synchronous too. If load deadlocks, enable patch 1 only in game sub-state 1, or only for `impl == *(jm+0x30)`.
25. **Patch 2: keep the FE out of the tick (high).**
    - Make jm vfn 0x30 (`sub_82E56108`) clear 0x83BF91A4 and return, or skip the vfn 0x2C(1) call at 0x8340A864-0x8340A878.
    - The AI1 join then returns at once, and the FE runs inline once per pass in the pre-pass (`sub_82E56D98`), as offline.
    - Without this patch, patch 1 would run the FE inside AI0 on every A tick.
26. **Optional pokes (high for addresses, medium for "not needed").**
    - gDoEvalImmediate = 1, gDoSetupSOMJob = 0 and byte 0x83AF2F58 = 0 move those stages back onto the game's own inline paths: KickMatrix, the SOM fan-out and the `sub_835CBB08` fan-out only (the other analysis forks, finding 16, ignore the byte). With patch 1 they only cut job overhead.
    - gCollisionUpdateJob = 0 changes the matrix itself: it adds the Collision Update SceneOp at build time (0x83352534). It must match on every copy and be poked between the TUNER_AI apply (0x828A48F8) and the matrix build (0x828A494C).
    - Leave `*0x83AA20F0` alone (finding 18).
27. **What still needs a job manager (medium).**
    - After patches 1 and 2, sim code still allocates handles, dependency nodes and contexts from the scheduler pools. jm and both schedulers must therefore exist.
    - No sim job needs a worker thread.
    - Workers remain for render-thread jobs and the audio scheduler. Match-load SimpleJob threads remain too.
    - A headless server with null render and audio needs only the scheduler objects and the load threads.

## Hooks for the probe build

| Function | Address | Purpose |
|---|---|---|
| `sub_828ADFD8` | 0x828ADFD8 | Tag the calling guest thread as the sim thread (thread-local flag). Count passes and ticks. |
| `sub_826FFA00` | 0x826FFA00 | Log every kick: thread, entry, return address, tick. (corrected) Read the entry from `job+0x18` (copied there by `sub_826FF248`), not through the descriptor at `job+0x54`: many descriptors live on the submitter's stack and are gone when a dependency release kicks the job later. Also log `job+0x52` (priority), `job+0x53` (affinity) and `job+0x50` (sequence). Patch 1 lives here. |
| `sub_826FF030` | 0x826FF030 | Log every job run: thread, entry (`job+0x18`), start and end tick. Shows helper-run foreign jobs and jobs that end after their tick. |
| `sub_826FD840`, `sub_826FD720` | 0x826FD840, 0x826FD720 | Log sim-thread waits that actually block, and which helper they use. (added) `sub_826FD720` is the semaphore wait behind ANT queue joins. Expect zero under patch 1. |
| `sub_82E56108` | 0x82E56108 | FEUpdate submit. Patch 2 lives here; log the flag 0x83BF91A4 every A tick. |
| `sub_82E56D98` | 0x82E56D98 | Log FE inline versus deferred, per pass. |
| `sub_828A48A8` | 0x828A48F8-0x828A494C | Read and poke the three tunables after the TUNER_AI apply, before the matrix build. |
| `sub_835F38F8`, `sub_835F3A88` | 0x835F38F8, 0x835F3A88 | Count sample-DB jobs in flight at each pair boundary. Hash item+0x100 results in both modes. |
| `sub_8293E690` | 0x8293E690 | Log `world+4` against `jm+0x30`, and whether CollisionReport is created. |
| `sub_83104CD0` | 0x83104F04 | Track when the CollisionReport handle completes, relative to the end of the A tick. |
| `sub_83077F80` | 0x83077F80 | CRT rand: log the thread and the caller. Catches rand on the sim thread from helper-run jobs. |
| `sub_833A4430` | 0x833A44A0 | Detect the FACEOFF double crowd kick (handle 0x83AD07F8 overwritten). |

## Open questions for runtime experiments

1. Does patch 1 complete a full match (load, faceoffs, fights, replays, intermission) without a deadlock? What does an A tick cost in CPU, default against patch 1? This feeds R3.
2. Is the NhlSportsWorld `world+4` equal to `jm+0x30`? Does any kick in a sim pass use another scheduler? (Static reading now says yes and no, finding 14; the log confirms.)
3. Which GameModeFlags (+3, +0xF, +0x11) are set in each online mode? That decides whether online play uses the FEUpdate job today.
4. Does db+0x80 change between a sample-DB kick and the job's start? Compare per-item results, default against patch 1.
5. Does CollisionReport finish after AI1 or after the A tick? What does it write?
6. How often does the sim thread run foreign jobs through the helper, and does any of them call rand?
7. D11 itself: one tick log, default against patch 1 (and against the tunables), with digests compared on 3 PCs.
8. Do worker threads and the sim thread have the same guest FP and vector control state (FPSCR, VSCR NJ)?

## Assumptions

- This is a title-screen dump. Runtime values are unknown: GameModeFlags, tunable overrides from gps.big, and ANT asset parameters such as NumJobs.
- The API meanings (create, start, dependency, release, wait) are inferred from the code. There are no symbols.
- Live play means game sub-state 1 with the A/B schedule from digest-3.
- Scene-op classes are named after the strings next to their vtables.
- Call graphs were followed through direct calls and vtable data references. Other indirect calls could hide more submitters. The single-kick argument in finding 1 does not depend on that walk.
- Pools grow on demand (finding 2), so deep synchronous nesting cannot run out of contexts. Stack depth on the sim thread (256 KB) is untested.

## Verification

Adversarial re-check against the image, static only. Verdicts are per numbered claim; "(corrected)" and "(added)" mark the edits above.

| # | Verdict | Evidence |
|---|---|---|
| 1 | CORRECTED | `sub_826FFA78` and `sub_82700238` each have one caller, the kick. The unfiltered lists are LIFO (0x827009A8 push, 0x827009C8 pop). A second, sleeping wait `sub_826FD720` exists. |
| 2 | CONFIRMED | The only store to +0xFA1 is 0x826FF5C8. 0x82700068 stores 0. `sub_82E56E28`'s config calls write only +0, +0xC and +0x18. |
| 3 | CONFIRMED | Vtable 0x820E0E18 slots 0x18, 0x24, 0x30 and 0x38. Names at 0x83A57088-0x83A57094. The ANT pointer is jm vfn 0x38 (0x8332A32C → `sub_83242130`). |
| 4 | CORRECTED | 0x82E54990 → `sub_826FE130(…, 0x10)` → `sub_826FEC78`, as stated; the list naming was wrong (LIFO). |
| 5 | CONFIRMED | 0x8340A6B8, 0x8340A878, 0x8340A88C. `sub_82E56108` uses priority 0 and affinity 0x1F. 0x82E54748 waits only when the flag is set. AI1 skips the join when game+0x38 == 5 (0x8340AAAC). |
| 6 | CORRECTED | The kick at 0x833A44A0 and the helper join `sub_834301A8` hold. Crowd queues are joined at once in `sub_8332E338` (0x8332E558), not on the next submit. |
| 7 | CONFIRMED | 0x83AD07AC and 0x83458688 are referenced only from `sub_83465780`. Callback bindings at 0x834658C4 and 0x83465948. |
| 8 | CORRECTED | The barrier, skater-job, wait and fallback addresses hold. The argument is 2.0 (0x82014268), not 1/30. |
| 9 | CONFIRMED | 0x83458000 and 0x8345858C use priority 1 or 0xFF and affinity 0x1F. gDoEvalImmediate bytes are 0. The gEnableNewInputSystem check (0x83457F28) skips stage 0 only. |
| 10 | CORRECTED | op+0x14 receives the scratchpad from `sub_83222710`. The scheduler goes to a per-op barrier job (0x83222470). Ops send through `*0x83AA20F0`. The conclusion stands. |
| 11 | CORRECTED | `sub_82C33B48` starts the job (0x82C33DE8) and stores its handle in cells (0x82C33EC8), once per chunk (`sub_82C34110`). `sub_82C2F808` joins a different handle. |
| 12 | CORRECTED | 0x82C33E5C copies descriptor 0x83BE0074 (ITK_UpdateJob). The pool and queue bullets were not re-traced. |
| 13 | CONFIRMED | Stage names are in `sub_82655518` (job entry, descriptor word 0x83B4C41C). Both graph builders are called from `sub_8264DFB0`. Wait at 0x8264FC6C. The atomics scan was not re-run. |
| 14 | CONFIRMED | Jobs created at 0x8293E7CC, 0x8293E878 and 0x8293E900 (gated by 0x83BC43A5). Chain start 0x8310516C, cells 0x83105194, handle copy 0x83104F04. No CollisionReport join found here either. `world+4` was traced (added). |
| 15 | CONFIRMED | [AP] descriptors at 0x83104D38-0x83104E10; scheduler check at 0x83104DD8. TOI: create at 0x83101C50, start at 0x83101C6C, wait at 0x83101C80. |
| 16 | CONFIRMED | Fan-out 0x835CBBCC, helper wait 0x835CBC30, byte check 0x835CBB28, inline call 0x835CBCF4. Waits at 0x835CAD28, 0x835E85CC and 0x835BD76C exist. |
| 17 | CONFIRMED | db vfn 0x3C (`sub_83563A78`) → `sub_835F39C8` → vfn 0x6C (`sub_835F38F8`) → vfn 0x68 (`sub_835F2848`), all in vtable 0x822907D0. Handle stored at 0x835F39B4; wait at 0x835F3AE4. The input-copy timing was not re-read. |
| 18 | CORRECTED | Inline fallback 0x83243ED4 and pre-join 0x83243DB4 hold. The crowd part was wrong. `sub_82C2F808` passes the unchecked scheduler to `sub_826FDE40` (0x82C2FB24 → 0x82C2FB68). |
| 19 | CONFIRMED | `sub_8335D1A8` is kicked from AI1 PostUpdate (vtable 0x8221E1BC, slot 0x14) and joined at 0x8335D238. ReplayPackFrameJob is joined through 0x82D63A10 → 0x8335D4B0. |
| 20 | CONFIRMED | SimpleJob vtables are used only by singleton getters, called from load gates and from the FE update (added). Render and audio jobs were not re-traced. |
| 21 | CORRECTED | Sample-DB items are joined only in the next AI0 (0x8340A970). Wording changed from "in flight" to "not yet joined". |
| 22 | CONFIRMED | 0x8346580C-0x8346581C set affinity 0x1F and priority 0. The fork claim stands with finding 10's mechanism. |
| 23 | CONFIRMED | Stage 1 (from 0x834584B8) has no gEnableNewInputSystem check. |
| 24 | CONFIRMED | The sync branch at 0x826FFA0C runs `sub_826FFB50`, `sub_826FF030` and `sub_826FFBA8`. 0x826FEB08 and 0x826FF1D4 fall back to the kick. Freedom from deadlock and tail-branch coverage cannot be shown statically (caveats added). |
| 25 | CONFIRMED | The flag's only writers are 0x82E54AC4, 0x82E56E1C and 0x82E58894. `sub_82E56D98` runs the FE inline when the flag is clear. |
| 26 | CONFIRMED | The Collision Update op is added when the live byte is 0 (0x83352534-0x83352540). TUNER_AI apply at 0x828A48F8, build at 0x828A494C. The 0x83AF2F58 scope was narrowed. |
| 27 | UNVERIFIABLE | Follows from claim 24; settled only by open question 1. |
