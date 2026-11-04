# R6: what the render thread reads of sim state

This is a static reading of the dumped NHL Legacy (Xbox 360) image. All addresses are guest addresses, and nothing was run. digest-3 and the verified notes (a8, a5, d11, r9, f1-f2) are taken as settled unless a finding below corrects them.

Confidence levels: **high** means read directly in the code; **medium** means inferred from code paths; **low** means a guess.

Terms. "Render" is the NHL Render Thread (entry sub_8345A958). "Sim-owned" means memory a sim tick writes: the R9-v0 arena categories, the sim statics of digest-3 S3 (object tables 0x83C1D080-0x83C1D3D4, G pointer 0x83C1E89C, AD 0x83C87508, UIN block 0x83C85EE0) and the NHLCameras fields that gate input (a8). "Replay-owned" means the replay module's PRESENTATION and REPLAY_BUFFER memory. Read lists come from direct-call closures (`simrefs.py`), with virtual calls followed only at the slots named. They are lower bounds. Scratch tools are in `<scratchpad>\re\work\renderreads`; the verifier's are in `<scratchpad>\re\work\r6-verify`.

## Question

R6: which sim-owned memory does the render thread, or a render job, read while a sim tick may be running? This covers the replay lock 0x83BFEAE0 and its users, the GameContainer lock 0x83BFEAA0, inline render (sub_8345AA48), camera state, the HUD and scoreboard, and bone and matrix sources. Which reads take a lock? Can a rollback restore between passes corrupt what render reads? Where is the narrowest point to hold render off, and what lock or handshake does a rollback need, for how long?

## Answer

- In a match, everything render does with game memory happens inside sub_8361D068. The render task calls it under the GameContainer lock (0x8361244C-0x83612458) and loops back to back, so it holds that lock almost all the time. No tick of live play takes that lock.
- What render draws (bones, puck, recorded camera, bench and crowd poses) is replay-owned. It is read under the playback lock 0x83C3D8D8 and the replay lock 0x83BFEAE0. The replay lock has 20 users, not 17. The sim takes the replay lock to record frames and in AI1's post-update, and takes both locks at faceoff resets. (added) Inside both, render's Bipeds Load also takes the anim lock 0x83C3DA70, which AI1's locomotion update holds on every live-play A tick, and the two sides take the anim and replay locks in opposite orders (finding 19).
- Render makes unlocked sim reads every frame: the camera snapshot sub_834665C0 (AD clock, UIN block, puck and carrier, players, team strategy), GameTeam (sub_83455018, conditional), the playback's gating words, and replay-UI pad and agent-table reads. (corrected) No HUD or scoreboard read was found on render, following direct calls only: the HUD is FE overlays that the FE update fills inside the A tick.
- Render also writes sim-owned memory: anim objects and ANT data (bench and crowd Load, plus the worker jobs it kicks), NHLCameras +0x1A0 and +0x1C8, and main-RNG draws. (corrected) Under R9-v0 only the anim and ANT data lie inside the capture. NHLCameras, its camera objects and the main-RNG state lie outside it unless the capture adds them (finding 16d).
- A restore that races render tears these reads (a one-frame cosmetic glitch) and mixes render's writes into the restored image. Display buffers lie outside the capture. Inline render cannot be used: the task re-arms itself and would recurse without end.
- A rollback needs the sim to hold 0x83BFEAA0 for the copy only, taking 0x83C3D8D8 and then 0x83BFEAE0 inside it if replay metadata is rewound. It must never hold the lock during re-simulation, and must not take it while a script handshake is pending.
- Render is blocked for the copy (estimated 0.1-2 ms). The sim first waits for render's current frame to finish: up to one render frame, 16.7 ms at 60 fps, mean about half. A park gate placed before 0x8361244C can make that wait close to zero.

## Findings

**Render loop and the inline path**

1. **Render runs continuously. (high)**
   - The render thread (sub_8345A958) polls byte RenderTrigger+0x11, with Sleep(1) between polls, and runs Trigger::Run (sub_834387A8).
   - The trigger (*0x83B6F02C) holds one task, the RenderModule task sub_83612350 (vtable 0x822C8D80; vfn 8 at 0x82DEF2C8 is a thunk to vfn 4). sub_8360FE58 registers it with period 0 (0x8360FEE4).
   - The task re-arms its own trigger at the end of every run (0x83612474-0x83612480), so frames run back to back.
   - (added) Two exceptions, neither in a match. While shutdown byte +0xE is set (sub_8360FF18), the task returns without re-arming (0x836123E0). While boot-flow byte +0xC is set (set by sub_8360FF88 at boot, cleared through +0xD by 0x83610080 when the boot-flow screens advance), it runs sub_8361D008 without the GameContainer lock (0x836123F8-0x8361242C).
   - The sim signals once per pass (0x828AE1F4, after the tick loop ends at 0x828AE1DC), never once per tick. During play the signal is redundant. The plan's row "suppress the render signal during re-simulation" needs no code.

2. **Inline render is dead code, and unusable as it stands. (high for the path; medium for the failure)**
   - sub_8345AA48 runs Trigger::Run on the caller's thread only when trigger+4, the thread object, is null (0x8345AA48-0x8345AA54).
   - App init always allocates that object (4 B, RENDER, at 0x828B1398) and creates "NHL Render Thread" (sub_8345A9C8 at 0x828B1408).
   - If a build nulled it, the task's self re-arm would call Trigger::Run again from inside the task, without end.
   - The scripts' render handshake also needs render running at the same time as the sim (finding 15; a5 #30). Inline, every stepped script would wait about 500 Sleep(1) calls.
   - So a server keeps the thread, as the plan already says.

**Locks**

3. **Replay lock 0x83BFEAE0 (enter 0x82FEC158, leave 0x82FEC168). (high for the list; medium for threads marked "via")**
   - It has 20 callers, not 17: 15 in 0x8335-0x8337, 4 in 0x82E45 (PresentationReplay) and 1 in 0x8340. The only other reference to it is its static initializer, sub_837C5F28.

   | Group | Functions | Thread | Work done under the lock |
   |---|---|---|---|
   | Playback | sub_83367988 (windows 0x83367A90-0x83367AC0 and 0x83367B1C-0x83367F84), sub_833676B8 | render | seek, decode, per-object Load, hide checks; the user-replay branch |
   | User replay | sub_8335CD18, sub_8335CD78, sub_8335CF18, sub_833680D0, sub_83368158 | render via replay vfn 0x18 sub_8335D030 (0x8361D0C8), sub_83363B60 and sub_83375228; sim via sub_83371880; FE via sub_829AE160; presentation via sub_83436648/sub_83436730/sub_83464940 | heap+0x5F0 position, +0x43E0 speed, +0x43DC flag |
   | Recording | sub_83371880 (ReplayModule::Update), sub_833678E8 (RecordFrame, 0x833678FC-0x83367970) | sim, B tick | frame index +0x43D8, objects' Save, bench and crowd matrix copies |
   | AI1 post-update | sub_83402BC8 (0x83402BDC-0x83402C40) | sim, A tick | vfn 0x30 of the 46 agents (0x83C1D318) and the puck; cameras vfn 0x34 |
   | Resets | sub_833751B8, sub_833532A0, sub_8335CCC8, sub_8335CE98, sub_8335CED8 | sim (FACEOFF enter sub_8331E8A8, faceoff reset sub_8341CA80, fights, script end); FE sub_829A2258 | clear frame index, position and heap; reset anim objects; disable playback; heap modes 2/0 |
   | Highlights | sub_83366048 | sim B tick; FE | highlight camera pick, with a short locked tail |
   | PresentationReplay | sub_82E45708, sub_82E45800, sub_82E45938, sub_82E459F0 | not traced | ring of 0x850-B stoppage frames (+0x390, count +0xBF4) |

4. **Playback lock 0x83C3D8D8, taken directly through the kernel CS thunks 0x8398CAEC/0x8398CADC. (high)**
   - It has four users:
     - playback sub_83367988 holds it for its whole run (0x833679C8-0x83367F8C);
     - sub_8335CCC8 sets the playback-off byte 0x83C31DD3 (callers: FE sub_829A2258, sub_83400D28);
     - sub_8335CE28 holds playback through +0x4418/+0x441C (caller: script end sub_834D2630);
     - sub_833751B8 is the replay reset (callers: FACEOFF enter, faceoff reset).
   - The lock order is always the playback lock, then the replay lock (0x8335CCE4 then 0x8335CCE8; 0x833751D4 then 0x833751D8).
   - SetLagParams (0x8335CE88) writes +0x43F4..+0x43FC with no lock, while playback reads them under this lock.

5. **GameContainer lock 0x83BFEAA0. (high)**
   - The render task holds it around sub_8361D068 whenever render is initialized (+0xA), boot-flow byte +0xC is clear (added) and the app object *0x83B6F028 exists (0x83612430-0x83612458). That covers all of render's work during a match.
   - Sim-side users touch only the game's lifetime: CreateGame sub_82FECBB8 (0x82FECC1C), set current game sub_82FEC5F8 (from FE sub_829D4D48), container teardown sub_82FEC550, and the post-pass sub_82FECA08. sub_82FECA08 runs every pass but locks only to delete a game whose lifecycle +0x24 == 5 (0x82FECA4C-0x82FECAC0).
   - FE sub_829A2258 clears the in-match byte 0x83BFE993 under this lock (0x829A23E0-0x829A23E8).
   - Correction to a8 #5: other users do exist, but none runs inside a tick of live play.

6. **Camera lock 0x83BFEA18 (0x82FEC198/0x82FEC1A8; 19 functions, 21 call sites). (high)**
   - On render, cameras vfn 0x28 (sub_83467E18), vfn 0x2C (sub_83468230) and sub_83467420 take it.
   - On the sim, vfn 0x30 (sub_83467B28, AI0), vfn 0x34 (sub_83467988, AI1, inside the replay lock) and vfn 0xC4 take it.
   - Gameplay code that writes the puck, players, AD or the UIN block never takes it.

7. **Two other locks matter only to render. (high)**
   - 0x83BFE9B8 (0x82FEC118/0x82FEC128) is used only by sub_8361D068, and only when +0x298 == 2.
   - The device lock (*0x83D94018, CS at +0x40, sub_828A3A88/sub_828A3B08) covers the scene draw.

**What render reads.** Direct closure from the render task, the replay-interface slots it calls and the camera slots: 2,571 nodes.

8. **Playback sub_83367988 (replay vfn 0x30, called at 0x8361D1D8; 178 nodes). (high)**
   - Inside both locks it reads three sim words:
     - SitcomData+0x34 (0x83C1D254, via sub_8330C998 at 0x83367EC0);
     - the current game's sub-state *0x83BFE998+0x2C (0x83367ECC-0x83367EE0);
     - ScriptsManager flags (*0x83C1E89C)+0x17C → +0x3EC bit 0x08 (0x83367E70-0x83367E94). The ScriptsManager update clears that bit each B tick (0x834D50F8).
   - The sim writes all three without either lock. They decide whether the 44 replay-owned biped blocks at module+0x281C are hidden. (corrected) Each word is one input among several. The ScriptsManager bit counts only together with replay-controller byte 0x83C476A7 (0x83367EA4). The Sitcom and sub-state words count only together with cameras vfn 0x230 (0x83367EF0).
   - Load runs per replay object (vfn 8, loop in sub_82D618C0 at 0x82D61928).

9. **Bench and crowd Load write into anim objects. (high)**
   - sub_835E72A0 (from sub_8336DD80) takes the object pointer recorded in the frame and writes its +0xF0 and +0xF4 (0x835E734C, 0x835E73A0).
   - It copies blobs into the buffers at *(+0x124) and *(+0x128) (0x835E7378, 0x835E73A4).
   - (corrected) sub_8336DD80 is slot 8 (Load) of the BipedsReplayObject vtable 0x821ED22C (Save sub_8336D470 at slot 4). Its 16-slot loop pairs each recorded object with crowd pose slot i (replay vfn 0x78 = mRenderCrowdPoseMatrices + i×0x740). These are crowd anim objects, ANIM arena memory per R9 X6 (CrowdAnimManager); the exact owner was not traced. Bench objects go through sub_8336CF98 → sub_8333C810 ('BenchAnimObjectResetter') and sub_83337800. (medium)
   - (corrected) The writes are not under the replay lock only. sub_8336DD80 also holds the anim lock 0x83C3DA70 around them (0x8336DF1C-0x8336DF5C, 0x8336E384-0x8336E3AC, and 0x8336D014-0x8336D040 in sub_8336CF98), and AI1 takes that lock in every live-play A tick (finding 19). (high)
   - (added) When +0xF0 > 0, sub_835E72A0 also makes ANT-band calls (sub_8323AD38, sub_832482E0) and kicks a 'CrowdAnimObjectResetter' job (entry 0x835E7230, submitted at 0x835E756C) that writes the object's ANT runtime data on a worker. All the handles are joined before the Load returns (0x8336E5D0, 0x8336E808, 0x8336E858), so the jobs end inside render's GameContainer-lock window. (high)

10. **Cameras read the sim every frame, outside any sim lock. (high for the reads; medium that every condition holds in live play)**
    - Every frame, vfn 0x2C (0x8361D1EC) calls sub_83467420 for the main, split and situation cameras (0x834684A4, 0x8346851C, 0x83468540).
    - Under the camera lock, that refreshes the camera state 0x83C92830 from live sim memory through sub_834665C0 (0x83467490), then runs the camera's vfn 8.
    - sub_834665C0 reads:
      - the AD clock (sub_833B7A78/sub_833B7AD8 on AD+0xC, 0x834668F0-0x83466908);
      - UIN block +0x1CA, +0x78, +0xB0 and +0x148 (0x83466914-0x83466934);
      - the puck pointer *0x83C1D274 and the carrier, through sub_834DCB18 → sub_834DC780, which reads the players at 0x83C1D278 and team strategy 0x83C1D26C (0x83466CE0-0x83466D0C);
      - team strategy queries (sub_83384D30 at 0x83466C3C/0x83466C50);
      - GameModeFlags 0x83AC5F60.
      - (added) through cameras vfn 0x19C (sub_83455770, 0x83466C94) and vfn 0xF0 (sub_834557D0, 0x83466CAC): the GameInterface settings *0x83C1D218 +0x38 (sub_834DC658) and the roster *0x83BFE99C (0x83455838). This list is a lower bound.
    - (added) sub_83467420 runs the snapshot and vfn 8 only when cameras vfn 0x250 is false and *0x83C927AC vfn 0x30 is true (0x83467448-0x83467480).
    - sub_83455018 reads GameTeam *0x83C1D610 +0x60 and +0x96D8 (0x83455084-0x834550A4), outside the camera lock. It is reached from vfn 0x2C (0x83468324) and vfn 0x28 (0x83467E84, 0x83467F10). (added) The read is conditional: cameras vfn 0x194 must return 2, AD+0x1B0 must be 0xEE or 0xFF or AD+0x1B8 set (0x83403848, another AD read), cameras +0x212 must be set and G non-null (0x83455030-0x83455080).
    - (corrected) The copy-in memcpy rewrites GameTeam at every vfn 0x20 call (digest-3 T10), but with the same bytes unless the FE data changed. So today's race rarely changes what render sees. A restore that changes those two u16 fields would.
    - vfn 0x28 rebuilds the main camera when +0x1FF or +0x1FE is set (sub_834672F8 at 0x83467FB4/0x83467FDC). It zeroes +0x1A0 outside the lock (0x83468018; a8 #5).

11. **Replay controller and user replay, every frame in a match (gate 0x83BFE993 at 0x8361D090; 273 nodes). (high for the reads; medium for their use)**
    - sub_83363B60 (0x8361D0F0) writes the kill flag through cameras vfn 0x84 and 0x64 (a8 #5).
    - sub_83375228 (0x8361D0E4) reads NHLController state (0x8360D598 at 0x83375354; 0x8360CD98/0x8360CD40 at 0x8337553C/0x8337554C).
    - It reads the agent table 0x83C1D318 (through sub_83365FB0 at 0x8337545C → 0x83365CF4) and the container pointers (sub_82FEC2B8).

12. **The scene draw sub_8361CAE8 (0x8361D25C; 1,114 nodes) references only container and current-game pointers. (medium: virtual calls were not followed)**
    - *0x83BFE99C in the scene switch sub_83618C08 (0x83618D04) and sub_83618E60 (0x83619458).
    - *0x83BFE994 in sub_83623B18 (0x83623B88) and sub_8363D750.
    - (corrected) These do not change only under the GameContainer lock. CreateGame stores *0x83BFE998 and *0x83BFE99C before taking it (0x82FECC00, 0x82FECC08), and so does sub_82FEC5F8 (0x82FEC618, 0x82FEC628). Only *0x83BFE9A0 and the teardown stores (sub_82FEC550, sub_82FECA08) are under it. None of these writes happens in live play, so render's reads are stable during a match. (high)

13. **The HUD and scoreboard read nothing on render. (medium)**
    - The GameStats pointer 0x83C1D120 has 217 code references (FE, gameplay and the 0x82DC-0x82DE band). None lies in the render closure.
    - The overlays are FE Apt movies: sub_829BD798 registers the 'OverlayCache*' set, for example 'OverlayCacheCLOCK' (0x820421A8), 'OverlayCacheEndofPeriodScore' (0x82041E94) and 'OverlayCacheGOAL' (0x820420F0).
    - The FE update fills them inside the A tick (FEUpdate job kicked at 0x8340A88C, joined at 0x8340AAD0, or run inline; d11 #5).
    - Render only draws FE output. RinkSide's live score reads those boxes as they are drawn (`src/live_score.h`). (corrected) sub_836BF9E8's direct closure (81 nodes) contains no FE function. The direct paths into the FE band are sub_8361C390 → sub_836244A0 → sub_83623E48 → sub_829CDE88, sub_8361C390 → sub_8363E640 → sub_8363D750 → sub_82986E38, and the scene switch sub_83618C08 → sub_8297C6C0.

14. **Bones and matrices are replay-owned; render never reads live poses. (high for the buffers; medium for "only")**
    - sub_8335C778 allocates the render buffers as PRESENTATION (category 0x12):
      - Replay::mRenderMatrices, 0x77A00 B (module+0x43B4);
      - mBenchPlayersPoseMatrices, 0x77A00 B (+0x43B8);
      - mRenderCrowdPoseMatrices, 0x7400 B (+0x43BC);
      - mRenderBrokenGlassPoseMatrices, 0x9C0 B (+0x43C0);
      - face bone position and scale buffers, 0x1DE80 B each.
    - Load fills the on-ice matrices on render. Save fills the bench and crowd matrices in the B tick, under the replay lock (digest-2a).
    - The anim players' PoseMatrixBuffers (+0x1A08/+0x1A0C; sim heap) have no reader in the render closure. The bone query sub_83378218 (agent table → +0x50 → +0x1A08) has its callers in the gameplay bands 0x834F-0x8359 and (corrected) at 0x83378668, none of them render-reachable by direct calls. The readers that matter here are:
      - biped vfn 0x30 sub_834FAEC0 copies both pointers into the agent's +0xB0 block (0x834FAED4-0x834FAEF4);
      - Save sub_8336D470;
      - BipedSaveCmpJob. sub_8336EF00 first copies the 44 agents' 0x90-B blocks to the static array 0x83C40200 (sub_833681A0, 0x83368200-0x83368214) and then kicks the job (0x8336EF74). The job (sub_83368240) follows +0x80 to the live pose for on-ice slots (0x833682E8), on a worker, until the B-tick record joins it.
    - R9-v0's category list leaves PRESENTATION and REPLAY_BUFFER out of the arena, so a restore does not touch these buffers.

15. **The engine already parks render for scripts, but the ack is conditional. (high for the mechanism; medium for the conditions)**
    - The sim's sub_834C2B20 sets 0x83CB363C = 1 and G+0x17C+0x589. It then waits up to about 500 rounds of FeApi vfn 0x40 plus Sleep(1) for render to clear the byte (0x834C2B5C-0x834C2B90).
    - Inside sub_8361D068, so under the GameContainer lock, render acknowledges (0x8361D2BC-0x8361D2C0) by setting 0x83CB363D and clearing 0x83CB363C.
    - In a match it acknowledges only while playback has not started (replay vfn 0x38 = byte 0x83C31DD2) or while (corrected) byte +4 of the render object is set. That object is *(render module+0x18), which the task passes in at 0x83612450; render module+4 is the trigger pointer and never null. sub_8361D068 recomputes +4 every frame (0x8361D124, 0x8361D254) from replay vfn 0x2C, object bytes +0x1565/+0x1566, the countdown byte 0x83CB2468 (set by script and camera code, e.g. ScriptItemShot start sub_8346CB80), replay vfn 0x3C and cameras vfn 0x250.
    - (added) A second, unconditional ack exists. The render frame-script command 'nisaiupdate' ("run the ai update in parallel with our scene dispatch"; command vtable 0x822D0FC4, Execute 0x8362F6C8) sets 0x83CB363D and clears 0x83CB363C whenever 0x83CB363C is set (0x8362F6E4-0x8362F6E8; a5 #30). Where the frame script runs it was not traced (medium).
    - After the ack, render sleeps up to 100 rounds of Sleep(1) (0x8361D2C8-0x8361D2EC). It waits for the sim to clear 0x83CB363D, which happens at the end of the ScriptsManager update (0x834D519C) or in sub_834C2508, sub_834D22C0 or sub_834D2630. (added) On timeout render clears 0x83CB363D itself and counts the event at 0x83D20B48 (0x8361D2F0-0x8361D300). The sim's own wait gives up after about 500 rounds without clearing 0x83CB363C (0x834C2B84), so that byte can stay set across passes until render acks.
    - The park point comes after all of that frame's sim reads. Because the ack depends on presentation state, rollback should not reuse this handshake. While a handshake is pending, render can hold the GameContainer lock for about 100 ms.

**Rollback consequences**

16. **A restore between passes overlaps render at an arbitrary point in sub_8361D068.**
    - (a) The replay-owned display buffers are untouched. Playback reads the replay metadata (+0x43D8, positions, heap buckets) under 0x83C3D8D8 and 0x83BFEAE0. If R5 rewinds that metadata, it must do so under the same two locks, in the order sub_833751B8 uses; otherwise playback can seek into half-rewound buckets. (high)
    - (b) The unlocked reads (camera snapshot, GameTeam, gating words, pads, agent table) can tear. The result is a one-frame camera or visibility glitch that clears on the next frame. These reads already race live ticks today. (medium)
    - (c) The pointers render follows (G, G+0x17C, the agent table, the puck pointer, the GameTeam pointer, the current game) lead to objects allocated at match load, which keep their addresses across a rewind. No render path to the per-player AI objects allocated on line changes was found. The crash risk is low but not excluded. (medium)
    - (d) Render writes sim-owned memory: anim objects and their ANT data (finding 9), NHLCameras +0x1A0 and +0x1C8 (which are visible to the sim; a8), and main-RNG draws (16 render sites; f1-f2). If such a write overlaps the copy, the restored image is not the one that was captured. This is the real reason to hold render off. (high that the writes exist; medium for the impact)
    - (corrected) Only the anim and ANT data are in R9-v0's arena. NHLCameras is a 0x300-B SYSTEM block allocated at app init (0x828B087C-0x828B0884), before any match. The factory sub_834616A0 builds every camera object as PRESENTATION (category 0x12, e.g. 0x8346176C). The main-RNG state is the static 0x83B3A88C (f1-f2 #14). So a restore does not rewind the camera gate fields at all, and render's writes there cannot corrupt the restored image. a8's sim-only shadow flag (a8 #22), kept inside the capture, is what keeps UIN gating exact under rollback. If a build adds NHLCameras or the RNG words to the capture, this paragraph applies to them. (high for the allocations)

17. **The narrowest hold point is the render task's call into sub_8361D068 (0x83612454), already bracketed by the GameContainer lock. (high)**
    - Every render-thread sim read and write found is inside that call.
    - The rest of the task (request bytes, sub_836100F8, the re-arm) touches no game memory.
    - The replay lock is too narrow. Camera updates (0x8361D1A0, 0x8361D1EC) and the replay controller (0x8361D0E4, 0x8361D0F0) fall outside its windows. (corrected) The playback's gating reads do not: they lie inside the second window (0x83367B1C-0x83367F84, finding 8).

18. **Lock behaviour and duration. (high for the behaviour; the durations are estimates)**
    - ReXGlue's guest critical section hands ownership to a waiter. RtlLeaveCriticalSection signals the event when lock_count shows waiters, and a render thread that re-enters then waits (`third_party/rexglue-sdk/src/kernel/xboxkrnl/xboxkrnl_rtl.cpp`, lines 379-446). Render therefore cannot starve the sim.
    - The sim waits at most for render's current sub_8361D068 call: up to one render frame (16.7 ms at 60 fps; mean about half; less when uncapped).
    - Render then waits for the copy: the plan's estimate is 0.5-0.8 ms per 8 MB.
    - Holding the lock during re-simulation would stall any stepped script for about 500 ms (finding 15).
    - (added) Evidence on where render waits. The GPU catch-up poll sub_827E2BC8 is reached from the scene draw inside the device lock (sub_8361CAE8 → sub_82676540 at 0x8361CDA0 → … → sub_827EC628 → sub_827E2BC8), so that wait is inside the locked call. D3D Swap sub_827F0F38 is not reached from sub_83612350 by direct calls (2,410 nodes). Its callers are reached only through vtable slot 0x8239E24C (sub_8272A798) or a function pointer to sub_827FA878 formed in sub_827FAFC0, which render init reaches. The frame-script command 'endeacgfxrender' (string 0x822D106C) suggests the frame ends inside the frame script, but the vblank wait's thread and position are unproven. (medium)

**Added by verification**

19. **Anim lock 0x83C3DA70 (enter 0x8335C568, leave 0x8335C578; static init sub_837EE970). (high for the users; medium for the deadlock path)**
    - A live-play tick takes it. AI1's gameplay update sub_83402CD0 first calls the locomotion update sub_83457C30 (0x83402CF4). That holds the lock for its whole body (0x83457C50-0x83458668) on every A tick in sub-states other than 0, 2 and 3. sub_8332A558 also takes it (0x8332A574-0x8332A58C).
    - Render takes it in the Bipeds Load (finding 9), inside the playback lock and the replay lock.
    - The orders are opposite. The direct-call path sub_83457C30 → sub_8342DF60 (0x83458098) → sub_83329AE8 → sub_833291F8 → sub_833275C0 → sub_833E0020 → sub_833DF850 → sub_8335CE98 (0x833E0008, the "fights" heap-mode reset) takes the replay lock while the anim lock is held. Render takes the replay lock and then the anim lock. A fight start that lands while render waits in the Bipeds Load can deadlock both threads, in the shipped game as well. Whether it ever fires was not shown.
    - For rollback: the restore needs no anim lock, because the GameContainer lock already excludes the Bipeds Load, and between passes the sim holds no lock. Re-simulating a fight start runs this path again with render live, the same exposure as live play.
    - It also means render's hold of the GameContainer lock can include waiting for the sim's A tick.

20. **Render jobs. (medium)**
    - The crowd Load's jobs are joined inside the Load (finding 9).
    - Render's job wait at 0x8336E808 passes helper 0x82E549D8, which calls sub_826FE130 with mask 0x20 (0x82E54A04-0x82E54A08). The sim's helper 0x82E54990 passes mask 0x10. Per d11 #4 that runs any ready LIFO job, so a sim job can run on the render thread inside render's GameContainer-lock window. This is harmless to a restore taken under that lock, but it adds foreign work to render's hold time.
    - The other render-thread jobs (Linearizer sub_836213E0, reached from the scene draw; EacGfx, TileToLinear and CrowdCullingJob per d11 #20) were not traced. Whether any one of them is still running after sub_8361D068 returns, or reads arena memory, is open.

## Hooks or design for the build

| Function | Address | Purpose |
|---|---|---|
| GameContainer lock | 0x82FEC178 / 0x82FEC188 (CS 0x83BFEAA0) | Sim brackets the restore copy only. This excludes every render read and write of game memory. |
| Playback lock | CS 0x83C3D8D8 (thunks 0x8398CAEC / 0x8398CADC) | Taken inside the GameContainer lock, before any replay-metadata rewind (R5) |
| Replay lock | 0x82FEC158 / 0x82FEC168 (CS 0x83BFEAE0) | The innermost lock, for the rewind. Order: GameContainer → playback → replay, matching render and sub_833751B8 |
| Park gate (optional) | sub_83612350, before 0x8361244C | If the sim has set "restore pending", render acknowledges and sleeps before taking the GameContainer lock. The sim sets the flag at the rollback decision, so the wait overlaps other pass work. |
| Precondition | bytes 0x83CB363C, 0x83CB363D | If either is set, defer the rollback one pass (finding 15). (corrected) Bound the deferral: 0x83CB363C can stay set for many passes. With only 0x83CB363C set, the cost of going ahead is at most one ~100 ms render park, not corruption |
| Anim lock (added) | CS 0x83C3DA70 (0x8335C568 / 0x8335C578) | Not taken by the restore. Probe: per-thread holder and wait time, and whether the fight path (0x833E0008) ever runs while render waits in the Bipeds Load (finding 19) |
| Probe: hold time | sub_8361D068 entry and exit | Histogram of render's hold per frame, which bounds the sim's wait |
| Probe: unlocked readers | sub_834665C0, sub_83455018, sub_83367988 | Calls per thread per frame; confirm they run every frame in live play |
| Compare mask | sub_835E72A0 targets: +0xF0, +0xF4, *(+0x124), *(+0x128) | Render-written bytes in arena objects. Leave them out of R2 byte compares, and leave them out of the restore if the probe shows it is safe. (corrected) This is a lower bound: add the ANT data written by the ANT-band calls and the 'CrowdAnimObjectResetter' jobs, and the bench path (sub_8336CF98, sub_83337800). Find them with a write-watch. |
| Render writes to gate fields | 0x83468018 (+0x1A0), sub_834674D8 (+0x1C8, store 0x83467510), sub_83363B60 → cameras vfn 0x84/0x64 | Covered by a8's shared patch. (corrected) NHLCameras is outside R9-v0's capture (finding 16d), so these writes do not touch the restored image. They matter only if a build adds the object to the capture. |
| Render signal | sub_8345AA48 at 0x828AE1F4 | Leave as is (once per pass, redundant during play) |
| Inline render | branch at 0x8345AA50; re-arm at 0x83612480 | Do not use. A build that forces it must also remove the re-arm, and it will hit script-handshake timeouts. |

## Open questions for runtime experiments

1. How long does render hold 0x83BFEAA0 per frame, and does the present or vsync wait happen inside it? This sets the sim's wait.
2. What does copying the real capture cost (R3, R9)?
3. Run R2 with the restore A/B tested, with and without the GameContainer lock. Count visible glitches, crashes, and byte-compare mismatches in render-written ranges.
4. How often is 0x83CB363C or 0x83CB363D set at a pass boundary, in live play and at stoppages?
5. Does a render-thread write-watch on the capture ranges during play confirm that the list in finding 16(d) is complete?
6. Which camera classes are live in each mode, and does their vfn 8 read sim objects beyond the snapshot?
7. Which threads run the PresentationReplay lock users (0x82E45708 and the others) and sub_833680D0/sub_83368158?
8. Does the GPU read any sim-owned memory directly, such as constants or vertex data that point at anim-player buffers?
9. (added) Does the in-match frame script run 'nisaiupdate' (finding 15), and at which point of the frame?
10. (added) Can the anim/replay lock inversion fire (finding 19)? Log render-thread waits on 0x83C3DA70 together with fight starts.
11. (added) Which render-thread jobs are still running after sub_8361D068 returns, and do they read arena memory (finding 20)?

## Assumptions

- The restore runs at a pair boundary between passes, after every sim job is joined (d11). The capture follows R9-v0, with PRESENTATION and REPLAY_BUFFER outside the arena.
- Closures follow direct calls. Virtual calls are followed only at the named slots: replay interface 0x18, 0x1C, 0x30, 0x34, 0x38 and 0x3C; cameras 0x28, 0x2C, 0x23C and 0x250; per-object Load vfn 8. The read lists are therefore lower bounds.
- Threads are assigned by call path from sub_83612350. Code reached from both threads is listed under both.
- The game runs on the vendored ReXGlue critical-section code, so a contended lock is handed to the waiter.
- "Every frame" means every render-module update in a match (byte 0x83BFE993 set), subject to the conditions cited.
- Nothing was timed. All durations are estimates.

## Verification

An adversarial re-check against the image. Every claim was re-read at the cited addresses with the helper, and the 2,571-node closure was recomputed from the same roots. Nothing was run.

| Claim | Verdict | Evidence |
|---|---|---|
| 1 | CONFIRMED | sub_8345A9C8 passes trigger+0xC to the thread, so it polls trigger+0x11 with Sleep(1). Trigger::Run reloads each task's countdown from its period (0x834387F4). The only add-task call on this trigger is 0x8360FEE4 (period 0). Re-arm at 0x83612480; the signal at 0x828AE1F4 follows the loop at 0x828AE1DC. Added: the +0xE and +0xC exceptions |
| 2 | CONFIRMED | 0x8345AA4C-0x8345AA54 tail-branches to sub_834387A8 only when trigger+4 is null. The thread object is 4 B, enum 19 = RENDER in the name table 0x839A80F0 (0x828B1398) |
| 3 | CONFIRMED | 22 enter sites in 20 functions (4 + 15 + 1). The only other xref is static init sub_837C5F28. Thread groups match the caller lists |
| 4 | CONFIRMED | xref 0x83C3D8D8: the four users plus init sub_837EE9E0. Lock order 0x8335CCE4→0x8335CCE8 and 0x833751D4→0x833751D8. 0x8335CE88 is a leaf with three stores and no lock |
| 5 | CONFIRMED | The helper is called only at 0x8361244C and 0x829A23E0. Direct users: sub_82FECBB8, sub_82FEC5F8, sub_82FEC550, sub_82FECA08 (+0x24 == 5 test at 0x82FECA4C). Added: the +0xC condition |
| 6 | CONFIRMED | 0x82FEC198 has 21 call sites in 19 functions, all in 0x8343-0x8346 |
| 7 | CONFIRMED | 0x82FEC118 is called only at 0x8361D14C. sub_828A3A88 enters *0x83D94018+0x40 at 0x8361CB1C and leaves at 0x8361CDA8 |
| 8 | CORRECTED | The three reads lie inside both locks (0x83367E70-0x83367EE0). sub_8330C998 reads 0x83C1D254; sub_834C2570 returns G+0x17C. Each read is combined with another condition (0x83367EA4, 0x83367EF0) |
| 9 | CORRECTED | The writes are confirmed. They are also under the anim lock (0x8336DF1C-0x8336DF5C). The objects are the crowd slots (0x83374F68). A job is submitted at 0x835E756C and joined at 0x8336E858 |
| 10 | CORRECTED | Snapshot reads confirmed at the cited addresses. The GameTeam read is conditional (0x83455030-0x83455080, AD via 0x83403848). The "torn today" claim overreached: the copy-in rewrites the same bytes |
| 11 | CONFIRMED | Calls at 0x83375354, 0x8337553C and 0x8337554C; 0x83365CF4 forms 0x83C1D318. vfn 0x84 at 0x83363FC8, vfn 0x64 at 0x83364344 |
| 12 | CORRECTED | The reference sites are confirmed. "Only under the lock" is wrong: there are stores before the lock at 0x82FECC00/0x82FECC08 and 0x82FEC618/0x82FEC628 |
| 13 | CORRECTED | GameStats: 217 references, none in the closure. The overlay strings at the cited addresses are referenced by sub_829BD798. The path through sub_836BF9E8 is replaced by direct paths |
| 14 | CONFIRMED | sub_8335C778 allocates enum 0x12 at +0x43B4..+0x43C0 with the stated sizes. Copies at 0x834FAED4-0x834FAEF4 and 0x83368200-0x83368214; job read at 0x833682E8. sub_83378218 and its six callers are outside the closure (direct calls only) |
| 15 | CORRECTED | Mechanism confirmed (0x834C2B44-0x834C2B90, 0x8361D2BC-0x8361D2EC, clears at 0x834C2558, 0x834D2324, 0x834D29E4 and 0x834D519C). "render-module+4" is wrong: r30 = *(module+0x18). Added: the 'nisaiupdate' ack 0x8362F6C8 and the timeout self-clear |
| 16a | CONFIRMED | Lock order as in sub_833751B8. Some metadata reads sit under the playback lock only (for example +0x43D8 at 0x83367A68) |
| 16b | CONFIRMED | No sim writer of these fields takes the GameContainer lock |
| 16c | UNVERIFIABLE | The allocation sites of G+0x17C, the puck and the agents were not re-traced |
| 16d | CORRECTED | NHLCameras is SYSTEM at app init (0x828B087C-0x828B0884), cameras are PRESENTATION (sub_834616A0), and the RNG is static 0x83B3A88C. None of these is in R9-v0's arena |
| 17 | CORRECTED | The hold point is confirmed. The gating reads are inside the replay-lock window 0x83367B1C-0x83367F84, not outside it |
| 18 | CONFIRMED | `xboxkrnl_rtl.cpp` 379-446: the waiter is woken with lock_count held, so a newcomer's CAS from -1 fails. 0x8398CAEC/0x8398CADC map to RtlEnter/RtlLeaveCriticalSection in the generated import table. Durations are estimates (UNVERIFIABLE) |
| Answer | CORRECTED | Bullets 2-4 amended as above. The lock prescription stands |
