# D4 and D5: can rendering or frame rate influence simulation results? (static)

Static reading of the dumped game image (title-screen dump), plus the port's sources and SDK patches in this repo. Nothing was run. "Tick" is a 60 Hz sim frame: A ticks run gameplay, B ticks run presentation and replay. "Record" is one merged 0xFC online record (2 frames). "Render" means the NHL Render Thread. Scratch scripts are in `<scratchpad>/re/work/gpufps/`. Each claim has a confidence: high, medium or low.

## Question

D5: list every GPU-to-CPU channel the game uses: occlusion queries, readbacks, resolves read by CPU code, memexport and visibility tests. Does any result feed sim state, for example AI visibility, camera-driven gameplay, or LOD that changes collision?

D4: list every place where render frame rate or render timing reaches the sim: the digest-3 handshakes, the 0x83BFE9B0 arm, the RenderTrigger, frame counters the sim reads, and the extra-tick rule (0x82FEC060 / sub_8313A808).

Then: what must be fixed or pinned on every copy, and is a null-GPU referee equal to a real-GPU client by construction?

## Answer

No GPU *value* reaches the sim. The image issues no occlusion queries, sim code never calls the D3D library, and everything the sim thread reads from the render side is computed by the CPU.

Render *timing* does reach the sim, through five channels:
- Every B tick that steps presentation scripts waits for a render acknowledgement. A copy rendering under 30 fps falls behind during stoppages. Where a script steps by wall time, the length of a stoppage in ticks depends on render timing. (added) There are two acknowledgement sites, not one (finding 11).
- Render-thread camera writes race the input gate (A8).
- AI1 projects points through the render thread's camera matrix. This changes overlay bytes only.
- Pass batching decides when the extra-tick rule repairs the phase at play start.
- (added) The main RNG is shared. Render-thread code draws from it per frame while crowd camera flashes run, and when cameras are rebuilt (finding 13, medium). So the position in the sequence where a sim-thread draw lands depends on render frames.

Pin these on every copy: the ns stopwatch driven from the tick (A5), A8 patch (d), one record per pass (D8), a constant projection, the same video mode and (added) a sim-only main-RNG stream if any gameplay consumer exists. A fixed render cap is then not needed for correctness, but the referee needs at least 30 fps or a stubbed handshake. (corrected) The stub must run on every copy, not only the referee, unless the FE pump inside the wait is shown to be inert (finding 18). A null-GPU referee is **not** equal by construction today. With these pins it is, apart from open items 1, 6, 7, 8 and 9.

## Findings

### GPU to CPU (D5)

1. **No occlusion queries in the image.** (medium-high)
   - A word scan of the whole image finds no PM4 type-3 header for EVENT_WRITE_ZPD (opcode 0x5B). The only hit, 0x83E34EA8, is in .reloc.
   - Code builds no such header either. The D3D library builds one-word type-3 headers with `lis 0xC000` for opcodes 0x10, 0x26, 0x2B, 0x36, 0x3B, 0x46, 0x54, 0x55 and 0x60-0x63 only.
   - (corrected) The library does not end at 0x827F9DC8. It continues to at least 0x82802CF8 (sub_827FBC00, sub_82802C20).
   - (added) Longer headers (`lis 0xC001`-`0xC004`) do build GPU-to-memory packets:
     - EVENT_WRITE_SHD at 0x827ED450, 0x827F99A8, 0x827FB5B0 and 0x82802C90;
     - MEM_WRITE at 0x827FB958;
     - REG_TO_MEM at 0x827F2BE4 and 0x827FBCCC (registers 0x1E7 and 0x397);
     - COND_WRITE at 0x827F5244 and 0x827F5364, and WAIT_REG_MEM at eight sites.
   - These are fences and write-backs that only D3D reads (finding 2). EVENT_WRITE (0x46) writes event types 6, 0xF and 0x19, so no sample count is written there either.
   - The query end sentinel 0xFFFFFEED, which Xenia-family command processors detect, appears nowhere, as an immediate or as a data word. (Re-scanned: no 0xFEED immediate in .text.)
   - This contradicts the SDK cvar note in `sdk/rexglue-vulkan-perf.patch` (`vulkan_async_occlusion_queries`: "NHL Legacy waits for some results"). See open question 1.

2. **Sim code never touches the GPU API.** (medium; virtual calls and heap pointers are outside both scans)
   - The sim's direct-call closure has 6,682 functions. Its roots are the pass sub_828ADFD8, the GameContainer tick sub_82FEC758, MainGame vfn 0x20 sub_8289FF38, the module updates and the trigger runner sub_834387A8. It contains no D3D-library function, even with the range extended to 0x82810000.
   - The render task's closure (sub_83612350, sub_8345A958) reaches 105 D3D-library functions.
   - Render-band code (0x8361-0x836F) stores, and gameplay-band code (0x8330-0x835F) loads, only one lis-addressed global: the handshake byte 0x83CB363C. The scan's other hits are stores into .rdata, which are scanner false positives.
   - (corrected) The scan misses channels that go through accessor functions or heap objects. Examples are the arm 0x83BFE9B0 (render writes it through 0x82FEC108), NHLCameras and the replay module. So it is not evidence that 0x83CB363C is the only channel.
   - From render code to the 0x8289-0x828B glue, the only such globals are service pointers and the matrix index 0x83D19B4C (finding 5).

3. **Readbacks and memexport serve only front-end and online features.** (medium; low for memexport)
   - CPU readbacks of rendered frames serve:
     - screenshots: ScreenshotMsg handlers in FE code and the Screenshot Manager at 0x8363CCF0-0x8363E330;
     - memory-card screenshot chunks (sub_8298EC10);
     - online thumbnails (sub_82BBC3F8);
     - the VP6 movie encoder (sub_83623E48, sub_836244A0).
   - None of these is reached from gameplay code. (added) Replay-module handlers (sub_8336EF90, sub_8336F070) post ScreenshotMsg requests. The results still go only to FE, memory-card and online code.
   - Effect parameters MEMEXPORTCONSTANT0-3 (0x822E51E4-0x822E5398, no code reference) show that some shader can use memexport. No CPU reader was found.
   - (added) Render-script cullers are CPU visibility tests on the render thread: "startplayerculling" (sub_8362F488) and "startcrowdculling" (sub_83632DE0). The player culler clears +0xC of replay-interface (*0x83B6DDE8) vfn 0x4C objects (0x8362F5F0, 0x8362F650). These are render-side objects; their readers were not traced.

4. **Vblank and flip counters stay inside D3D.** (medium-high)
   - The vblank handler sub_827F0C58 counts vblanks (device+0x4238) and flips (+0x4250). It calls a callback at +0x4234 only if one is set.
   - No code stores one. The only store with that offset (sub_832F4658) targets the unrelated global 0x83D94234.
   - Only D3D code reads the counters: sub_827F0D88, sub_827FB1B8, sub_827F1C88 and sub_827FBC00.
   - So the port's cap (`src/frame_pacing.cpp`: cvar `guest_vblank_rate` plus the present interval) paces only the render thread.

5. **A visibility test runs on the sim thread.** (high for the path)
   - INhlRenderUtil (*0x83B6DCC8, vtable 0x82014330) projects world points through the 64-byte matrix at 0x83D19FD0 + 64 × (u16 at 0x83D19B4C). Its entries are vfn 0x18 sub_828A46E8 and vfn 0x1C sub_828A4738.
   - Only render view code writes the matrix and its index: sub_836673D8 and sub_83667C08.
     - They flip the index (0x83667A1C, 0x8366869C) before writing the new matrix, so a reader can see a half-written one.
     - sub_83667C08 runs from vfn 0x3C (sub_83669BA0) of the view object built in render init: sub_836120F8 → sub_83618890 → sub_8366B968 → sub_8365D098.
   - The sim calls it on every A tick when GameModeFlags (0x83AC5F60)+0xF is set: sub_8340AA80 (AI1) → sub_83408308 → sub_83402C60 → sub_835289E8 → sub_83527F70 → sub_833E0F48 (once per team, with `this` = strategy singleton *0x83C72948) → sub_833CD748 → sub_833CD5A0 / sub_833CD6A0.
     - (added) The +0xF test is at 0x83527F98, and sub_833B8110(1) must also be false. sub_835289E8 has a second caller, sub_8340A4C8 (from sub_83377790).
   - A second path builds overlay payloads: sub_833DE698 / sub_833DE7C0 → sub_833DDA90 → sub_833DB458. FE code (sub_829EF510) also reads the matrix.
   - (added) INhlRenderUtil vfn 0x20 (0x8289F8F8) returns a pointer to the live matrix; no direct caller was found. Only sub_833CD5A0 and sub_833CD6A0 call the service getter 0x8289F3A0, and both use vfn 0x18.

6. **The projection changes only overlay state.** (medium)
   - sub_833CD748 projects four points: the agent indexed by tPuck+0xB4, the puck, and the object at +0x1A8 of each team (0x83C1D26C table). It tests them against a team-side screen region (0x833BB7F0).
   - It stores the result per team in the strategy singleton at +0/+1. On a change it sets refresh flags at +0x84..+0x93 (0x833BB620) and posts OverlayEvent::Update.
   - Every reader of these bytes only builds overlay payloads or clears the flags: sub_833CD748, sub_833DA558, sub_833DAD30 and sub_833CD948. This comes from a taint scan of 50 functions reached with the singleton as `this`. (Re-checked: an independent scan of 21 functions reached that way finds the same four readers, and each posts OverlayEvent::Update.)
   - So camera choice and render timing change sim-thread memory, but no gameplay decision reads it.

7. **Display mode reaches camera state.** (medium)
   - INhlRenderInfo is *0x83B6DD04 (vtable 0x822C8D90), registered under that name at 0x836122D4. The service map swaps the names of 0x83B6DD04 and 0x83B6DD18.
   - It answers two queries:
     - vfn 0x18 (sub_83630C28): widescreen or HD, from XGetVideoMode (import 0x8398CBCC);
     - vfn 0x1C (sub_83630C70): the aspect ratio, from the video mode or the back buffer.
   - NHLCameras caches both answers: vfn 0x274 (sub_83433C30) at cam+0x2F0, and vfn 0xE8 (sub_83433C88) at cam+0x2F4.
   - sub_834665C0 copies the flag into camera state +0x344 (0x834669F0). (corrected) It runs on both threads: from vfn 0xC4 (sub_834677A0) and vfn 0x34 (sub_83467988) on the sim thread, and from the render-thread camera rebuild sub_834672F8 and sub_83467420. The render view uses the aspect ratio.
   - The value is the same on every copy as long as the SDK reports one video mode.

8. **LOD and collision.** (medium for render LOD; low for the ANT types, which are data-driven)
   - Render LOD (LodManager, created through render request +0xB, sub_8361E088; meshes `lod0`/`lod1`) only picks meshes. The renderer draws replay frames.
   - (corrected) The bipeds' collision proxies, not the puck's, are posed in PhysicsModule from sim-side data. sub_83362190 walks the 44 bodies at PhysicsModule+0x1A0 and passes body+0x14 → +0x80/+0x84 to sub_834CC780.
   - The nets are PhysicsModule objects (sub_83359430, called from the ctor sub_833705C0). So render LOD cannot reach collision.
   - Two gameplay ANT types do carry a camera distance. (corrected) Both are registered from the one-time ANT init sub_8332A2D8, not sub_8332A3C0, which reaches neither by direct calls:
     - LodLayersControllerAsset: sub_82E1FDC0 → sub_82E16C68 → sub_82E06C80;
     - LevelOfDetailFeatureAsset: through sub_82CBF580 and the thunk 0x82D19B40 → sub_82D19AC0.
   - Their fields are:
     - LevelOfDetailFeatureAsset, field CameraDistance (sub_82D19AC0);
     - LodLayersControllerAsset, fields CameraDistance, LodDistancesNear and LodDistancesFar (sub_82E06C80).
   - No code writing a camera distance into ANT was found (open question 6).

### Render timing to sim (D4)

9. **Passes are not paced by render.** (high)
   - sub_828ADFD8 never waits on render. At the end of each pass it calls 0x8345AA48(*0x83B6F02C). That sets the RenderTrigger flag (+0x11), or runs the render tasks inline when no thread object exists (that inline path recurses, 12d).
   - The pass sleeps 1 ms only when no tick ran (0x828AE210).
   - The render thread (sub_8345A958) polls every 1 ms, and the render task re-arms its own trigger (0x83612480).
   - So pass batching follows record arrival and CPU time. Render reaches it only through finding 11 and lock contention. The replay lock 0x83BFEAE0 is shared by AI1's post-update sub_83402BC8, ReplayModule sub_83371880 and render playback sub_83367988.
   - (added) The render task runs sub_8361D068, handshake waits included, under the GameContainer lock 0x83BFEAA0 (0x8361244C-0x83612458). The sim never takes that lock; its only other user is FE sub_829A2258. sub_8361D068 runs only while the app pointer *0x83B6F028 is set (0x83612440).

10. **Boot handshakes and the 0x83BFE9B0 arm.** (high for the code; medium for the consequence)
    - The four boot requests (digest-3 D11) gate boot only.
    - 0x82FEC0F8 (set 1) is called only by load step sub_8289FB28.
    - 0x82FEC108 (set 3) is called only by the render scene switch sub_83618C08, at 0x83618E50. That happens after the switch completes and render+0x1565/+0x1566 are clear.
    - The readers are load gate 14 (0x828AD3E0), the trigger gate in sub_8289FF38 (0x828A0030) and the FE flow handler sub_829A92D0 (0x829A9F48). (added) The scene switch itself also reads it (0x83618CF4, 0x83618E44). Nothing resets it within a match.
    - (added) When gate 14 passes, it sets the in-match byte 0x83BFE993 (0x828AD3F4 → 0x82FEC658). Render's camera and replay work and its no-acknowledge test (finding 11) read that byte through 0x82FEC148.
    - Records are not consumed before the queue swap at load step 24 (R8 finding 22). So the arm's timing changes load latency and backlog, not record content.

11. **The script handshake ties B ticks to render frames.** (high)
    - Sim side: before every script step (0x834C649C in sub_834C6388, PresentationModule, B ticks), the sim calls sub_834C2B20. So do script stop (sub_834D2630), shot end (sub_8346A9C8) and replay-camera classes in the 0x8346 band.
      - sub_834C2B20 sets request byte 0x83CB363C.
      - It then loops about 500 times (FeApi vfn 0x40 FE pump, then Sleep(1)) until render clears the byte.
      - (added) It returns at once, without a request, when +0x589 is already set (0x834C2B40). Script stop calls it (0x834D2718) and later clears +0x589 and 0x83CB363D itself (0x834D29E0-0x834D29E4). So a later step in the same scripts update can wait a second time.
      - (added) The scripts update sub_834D50D8 also runs on the SYNCHING-exit A tick (0x8330D4EC), so a step and its wait can land on an A tick.
    - Render side: the render module update sub_8361D068 runs once per render frame.
      - At 0x8361D27C-0x8361D2C0 it acknowledges by setting 0x83CB363D and clearing the request.
      - It does not acknowledge when, during a match, ReplayModule vfn 0x38 is true and render+4 is clear. Render+4 is set from sub_83613660, replay and camera state, or the shot frame countdown 0x83CB2468.
      - After acknowledging, it waits up to about 100 × Sleep(1) until the scripts update clears 0x83CB363D (0x834D519C). Timeouts are counted at 0x83D20B48. The wait at 0x8361D2E0 also runs when this update did not acknowledge, whenever 0x83CB363D is still set.
    - (added) A second acknowledgement site exists. Render-script command "nisaiupdate" (vtable 0x822D0FC4, registered by sub_836374C8; help text "run the ai update in parallel with our scene dispatch") executes 0x8362F6C8.
      - That command sets 0x83CB363D and clears the request (0x8362F6E4-0x8362F6E8). It neither waits nor makes the replay/render+4 test.
      - The render script is game data, not in the image. Whether the shipped script runs this command, and where in the frame, is unknown (open question 9). A5 finding 30 cites this site; the note had dropped it.

12. **What the handshake does to results.** (high for a and d; medium for b and c)
    - (a) At most one script step runs per render frame. Steps happen only in sub-state 2 or while an ICE cinematic plays; live play does not step scripts. In those phases a copy below 30 fps cannot keep up with 30 records/s. This is a static mechanism for the "under ~31 fps slows peer Versus" report.
      - (corrected) Strictly, it is one step per acknowledgement. If the render script runs "nisaiupdate" after the check in sub_8361D068, one frame can acknowledge twice, and the threshold falls toward 15 fps. This depends on data (open question 9).
    - (b) The step is the wall delta when the top script's vfn 0x28 is true or ICE plays; otherwise it is a fixed 2.0 frames (A5 finding 5).
      - In the wall-delta cases the wait for a render frame is part of the delta.
      - So the length of a stoppage in ticks depends on render timing, most visibly in catch-up.
    - (c) The FE pump inside the wait runs a render-dependent number of times (A5 finding 30).
    - (d) (corrected) A copy without a render thread object is not a working configuration. sub_8360FE58 stores the RenderTrigger (*0x83B6F02C, passed at 0x828B144C) at render module+4 (0x8360FE7C). The task re-arms that same trigger (0x83612480). Without a thread object, 0x8345AA48 runs the trigger inline (0x8345AA54), so every task run starts another one: unbounded recursion from the first boot request. A referee must keep the thread object, or replace the task.

13. **Render-thread camera writes and the main RNG.** (high for the A8 part; medium for the RNG)
    - Camera writes (A8 findings 4, 5, 17):
      - render vfn 0x28 zeroes the cut-in id without taking the camera lock;
      - the render pass and replay playback write the kill flag +0x1C8.
      - The tick these land on depends on render timing, and it decides UIN's input gate.
    - The main RNG is shared between threads. Render-band draw sites: sub_8364C480, sub_83673E50, sub_836749F8, sub_836857D0, sub_83690D88, sub_83691678, sub_836917E0, sub_83693EF8 and sub_836DEF80.
      - Most are setup paths: skate-spray and crowd camera-flash buffers, and crowd and coach setup.
      - (corrected) sub_83673E50 is not a setup path. It triggers crowd camera flashes and draws once (0x83673EEC) for each flash slot whose interval has elapsed. Its chain is sub_8365DF10 → sub_83674DC0 (0x836750F0), where sub_8365DF10 is a render callback installed by sub_83665000 (0x83665050). So its draw count follows render frames and wall time (medium).
      - (added) A8 finding 17 lists further render-thread draws: camera rebuilds and ctors under vfn 0x28/0x2C.
      - (corrected) F1-F2-D10 showed that online restores never draw (its claims 20, 26). It left the per-thread draw census open (its open question 6). The ANT RandomizerFeature bind (A5 finding 27) and the sim-thread camera draws (sub_83433228, the cut-in ctors) remain consumers. So where a sim-thread draw lands in the sequence depends on render frames.

14. **The sim reads no render frame counter.** (medium)
    - The pass counter app+0x10 (incremented at 0x828ADFF8) has no reader.
    - app+0x1C (skip counter) and 0x839ACC38 (0x828AE180) count ticks.
    - The render frame countdown 0x83CB2468 is written by sim code (shot start/end, ScriptsManager init) and read only by render. (corrected) The 0x8346 camera classes of open question 8 also store it, on a thread not yet known. Render reads and decrements it (0x8361D110-0x8361D13C).
    - These are render-only: the render frame index ((render+0x38)+0x81), the render stopwatch 0x83D208C0 and the timeout count 0x83D20B48. D3D counters are covered in finding 4.

15. **The extra-tick rule.** (high)
    - sub_8313A808 returns the queued frames (+0x10) rounded down to even and capped at 10, or 0 below 2.
    - When the current game's vfn 0x24 is true, it adds one frame to the head record and to the count, and sets +0x14 (0x8313A854-0x8313A894). The call chain is 0x82FEC060 → sub_82FEBF68 → sub_83438878: the first phase-0 entry's countdown is non-zero, so the next fire is a B tick.
    - It never acts with fewer than 2 frames queued.

16. **When the phase can be odd.** (medium)
    - In play the trigger fires on every tick.
    - The team-mode skip sub_828A0360 skips only in pairs, so it cannot flip the phase:
      - app+0x1C advances once per tick while every valid slot carries 0x200;
      - it skips at 5 and 6 and resets at 6;
      - (added) it also resets to 0 on any tick without 0x200 on all slots (0x828A03FC);
      - flag words are constant within a record, so the counter stays even. A 3-frame record (the extra frame) inside a 0x200 run could leave a single skip, but the extra frame applies only in the play-start window.
    - The phase flips only at play start:
      - gate 25 (game+0x44, 0x828AD408) opens on the tick the FE acknowledgement is first seen;
      - steps 26-28 run one per tick, because gates 26 and 27 always pass (table 0x82013F10). (added) Step 26 is empty; step 27 is sub_828A9BE8 and step 28 is 0x828AD2EC;
      - the lifecycle latch fires the trigger one tick later, so the first A tick is the 4th tick.
    - The inline FE sets the acknowledgement between passes, so that tick is a record's second frame on every copy.
      - (unverifiable) The setter MainGame vfn 0x30 (0x8289F9D0) is called from the flow handler sub_829A4E50, which is reached only through vtable word 0x8203E1C0. Neither the inline FE update sub_8299B4A8, the per-tick bridge sub_829978F8 nor the pump sub_82996650 reaches it by direct calls. The pump has about 90 call sites. So "between passes" is an assumption (open question 7).
    - Until the copy's first pass start with ≥ 2 frames queued, its B ticks see the *next* record's flags. The extra frame then repairs the phase.
    - How long that window lasts follows pass batching: CPU, network and render timing (findings 9, 11).

17. **Port side.** (high)
    - Native online keeps the host guest clock (`documentation/archive/online-fps-pacing-audit.md`).
    - The legacy `NHL_NETPLAY` mode advances guest time once per VdSwap (`src/netplay.cpp`, NetplayGuestTicks, installed at line 622). There, frame rate *is* the sim clock. Server work must not build on it.

18. **What to pin on every copy.**
    - (a) GPU values: nothing observed reaches the sim. As insurance, make the SDK write a fixed fallback occlusion count, keep `vulkan_async_occlusion_queries` off, and report one video mode on every host, the referee included.
    - (b) Drive the ns stopwatch 0x83BF9248 from the tick (A5). This removes 12(b).
    - (c) Apply A8 patch (d), parts 1 and 2. This removes finding 13's effect on UIN.
    - (d) Hook sub_828A46E8 and sub_828A4738 to return a fixed off-screen point. Alternatively, leave singleton +0..+1 and +0x84..+0x93 out of digests.
    - (e) One record per pass (D8). This makes finding 16's window identical on every copy.
    - (f) (corrected) A seed rule alone is not enough, because render-thread draws advance the same generator every frame (finding 13). If any gameplay consumer is live, give sim-thread callers of 0x82775F58 their own stream, seeded from the match and saved with the snapshot.
    - (g) (added) Use the handshake stub (hooks table) on every copy, or show that the FE pump inside the wait is inert. Otherwise clients pump the FE a render-dependent number of times inside B ticks and a stubbed referee never does (12c).
    - A fixed render cap is then not needed for correctness, and it would not remove jitter anyway. Every copy does need ≥ 30 render fps during scripted stoppages, or a handshake that never waits (finding 12a).
    - A6's 10-30 fps referee cap would hold scripted stoppages to the cap's rate.

19. **The null-GPU referee.** (medium)
    - It is equal on GPU values by construction (findings 1-4).
    - It is not equal on render timing: its render rate and latency differ, and findings 11-13 and 16 carry that into sim state.
    - After the pins in finding 18, rendering is no longer an input to the sim. The referee is then equal by construction, except for open questions 1, 6, 7, 8 and 9.
    - It must still keep a render thread object running sub_8361D068, or emulate the boot acknowledgements, the arm and the handshake acknowledgement. (corrected) Without a thread object the task recurses (12d), so emulation means replacing the render task, not just dropping the thread.

## Hooks or design for the build

| Function | Address | Purpose |
|---|---|---|
| Script handshake, sim side | sub_834C2B20 | Log tick, loops and ns waited. Referee stub: set this+0x589 = 1 and return without setting 0x83CB363C. sub_834D50D8 still clears it, and render then never waits. |
| Handshake, render side | sub_8361D068, 0x8361D2BC / 0x8361D2F4; (added) "nisaiupdate" 0x8362F6C8 (store at 0x8362F6E4) | Log each acknowledgement, which site gave it and the wait count, with the sim tick. Track timeouts at 0x83D20B48. |
| Script step | sub_834C6388 | Log the branch and step size per B tick (with the A5 hook), to compare stoppage length in ticks across caps. |
| Projection pin | sub_828A46E8, sub_828A4738 | Observe: log input, output and thread. Pin: return a constant off-screen point on all copies. |
| Overlay bytes | sub_833CD748 | Log singleton +0/+1 and +0x84..+0x93 before and after, per team. |
| Matrix writers | sub_836673D8, sub_83667C08 | Count index flips per second, a render-frame counter for correlation. |
| Online count | sub_8313A808 | Log +0x10 on entry, the returned count, +0x14 and head byte3. D8: return at most 2 (+1 when the extra frame applies). |
| Phase predicate | 0x82FEC060 | Value at each pass start. |
| Load steps | sub_828AD428; (corrected) gate function sub_828AD300, gate 25 at 0x828AD408 | Step index per tick for steps 24-28, and the frame-in-record of each step. |
| First fire | sub_8289FF38 (arm check 0x828A0030) | Tick and frame-in-record of the first trigger fire, per copy. |
| Skip check | sub_828A0360 | app+0x1C and the return value per tick. |
| Arm | 0x82FEC0F8, 0x82FEC108 | Thread and time of set 1 and set 3. A render-less referee sets 3 itself once 1 is set. |
| Display mode | sub_83630C28, sub_83630C70 | Log on every copy; they must match. |
| Main RNG | 0x82775F58 | Draws per thread per render frame, at each cap. (added) Tag caller LR so sub_83673E50 and the camera ctors are separated. |
| SDK occlusion | `WriteGuestOcclusionResult` (host) | Count calls and log addresses. Expected 0; if not, watch guest reads of those addresses. |
| SDK memexport | `memexport_ranges_` (host) | Count draws with memexport during a match. |

## Open questions for runtime experiments

1. Does the SDK ever write an occlusion result or see memexport during a match? If so, which guest code reads the target memory?
2. D4: run copies at 30, 60 and uncapped.
   - Prediction: live-play records match.
   - Stoppage lengths in ticks differ only for wall-delta scripts and ICE, and only without the A5 hook.
   - The record of the first extra frame differs unless D8 holds.
3. On the null-GPU referee, does render acknowledge every frame (ReplayModule vfn 0x38, render+4)? What step rate does it reach at 10, 20 and 30 fps (A6)?
4. Is GameModeFlags+0xF set online? It gates the projection path and A8's cut-in dispatcher.
5. With the projection pinned, do digests of copies with different cameras still differ outside A8's fields?
6. Do gameplay rigs in `anim.cba` use LodLayersController or LevelOfDetailFeature? Is CameraDistance ever non-zero?
7. Can the FE acknowledgement (game+0x44) land mid-pass, through the per-tick FE bridge or the handshake's FE pump? Log the first A tick's frame-in-record on each copy.
8. Which thread runs the 0x8346-band callers of sub_834C2B20? On the render thread they would wait for themselves. (added) They are camera-class slots: vtable 0x822323E0 slots 0xC/0x10 (sub_83463DB0, sub_834646A8), the class at 0x82232414 (sub_83469480, sub_83465390, and sub_83468858 via slot 0x14), and ScriptItemShot end sub_8346A9C8. Several also write ScriptsManager +0x589, +0xAC (average reset), +0xE4 and +0x3EC, and the countdown 0x83CB2468. On the render thread, those writes would be one more render-to-sim channel.
9. (added) Does the shipped render script run "nisaiupdate", and before or after sub_8361D068's check in the same frame? Log both acknowledgement sites per frame.

## Assumptions

- The image is the title-screen dump. Cross-references are heuristic, and the closures follow direct calls only.
- One render module update runs per presented frame.
- 0x826708C8 sleeps for the ms value its argument points to (SleepEx-like at 0x83067720) and yields through sub_830696E8 at 0.
- (added) The render script (game data) was not available, so render-script commands are known only by their registration (sub_836374C8).
- XGetVideoMode is named from the generated import table.
- The SDK reports the same video mode on every host and on a null GPU.
- During load the FE runs inline once per pass. FEUpdate job mode starts only in sub-state 1.
- Online modes leave the practice and tutorial flags clear (as in A5).
- Digest-3, A5, A8, R8 and F1-F2-D10 claims are cited, not re-verified.

## Verification

An adversarial re-check against the image with the helper, static only. Scratch scripts are in `<scratchpad>/re/work/d4d5verify/`.

| Claim | Verdict | Evidence |
|---|---|---|
| Answer | CORRECTED | Added the fifth channel (shared main RNG) and the second acknowledgement site; the stub must run on every copy. |
| 1 | CONFIRMED | Only 0xC0005B01, at 0x83E34EA8 (.reloc); no `lis 0xC0nn` build of opcode 0x5B; no 0xFEED immediate. D3D fence packets and range end added. |
| 2 | CORRECTED | Closure reproduced (6,682; no D3D up to 0x82810000) and band scan reproduced; the blind spot for accessors and heap objects added. |
| 3 | CONFIRMED | MEMEXPORTCONSTANT0-3 have no code reference. ScreenshotMsg users are FE, render and replay-module request handlers. |
| 4 | CONFIRMED | Counters at 0x827F0C80/0x827F0CD4, callback test 0x827F0D20. The only disp-0x4234 stores are in sub_832F4658 (0x83D94234). |
| 5 | CONFIRMED | Vtable 0x82014330 +0x18/+0x1C; flips 0x83667A1C/0x8366869C precede the vector stores; chain by direct calls; +0xF test 0x83527F98. |
| 6 | CONFIRMED | sub_833CD748 at 0x833CD758-0x833CD92C; an independent this-taint scan finds the same four readers. |
| 7 | CORRECTED | 0x83630C3C/0x83630C84 read the video mode. sub_834665C0 also runs from render-thread camera code. |
| 8 | CORRECTED | sub_83362190 walks 44 biped bodies (count at 0x833621A4). The ANT types are reached from sub_8332A2D8, not sub_8332A3C0. |
| 9 | CONFIRMED | Due count fixed at 0x828AE118; Sleep(1) only with no tick (0x828AE200-0x828AE210); 0x8345AA48-0x8345AA5C. |
| 10 | CONFIRMED | Accessors 0x82FEC0C8, 0x82FEC0E0, 0x82FEC0F8 and 0x82FEC108 and their callers; arm set after the +0x1565/+0x1566 tests (0x83618E0C-0x83618E50). |
| 11 | CORRECTED | Second acknowledgement site at 0x8362F6C8 ("nisaiupdate"); early return 0x834C2B40; caller at SYNCHING exit 0x8330D4EC. |
| 12a | CORRECTED | Holds per acknowledgement. A second per-frame site exists; whether it runs depends on the render script. |
| 12b-c | CONFIRMED | Branches at 0x834C63F4-0x834C6494. The wait at 0x834C649C precedes the averaged step. |
| 12d | CORRECTED | 0x8360FE7C stores *0x83B6F02C at module+4. Re-arm 0x83612480 → inline 0x8345AA54 recurses. |
| 13 | CORRECTED | sub_83673E50 draws per elapsed flash slot (0x83673EEC). F1-F2-D10 left the consumer census open. |
| 14 | CORRECTED | The app is *0x83B6F028 (0x828B2458), and none of its eight referencing sites loads +0x10. 0x83CB2468 is read only at 0x8361D110-0x8361D13C; camera-class stores (0x83463E2C, 0x83468888) were added. |
| 15 | CONFIRMED | 0x8313A81C-0x8313A894; MainGame vtable 0x82014380+0x24 = sub_82FEBF68; sub_83438878 returns the first phase-0 countdown. |
| 16 | CONFIRMED / UNVERIFIABLE | Mechanism holds: gate table 0x82013F10, step table 0x82013EF0, reset 0x828A03FC. "Ack between passes" rests on a virtual-only path. |
| 17 | CONFIRMED | src/netplay.cpp line 622 installs NetplayGuestTicks; the audit's native-online row matches. |
| 18 | CORRECTED | (f) A seed rule alone is not enough; (g) the stub must run on every copy. |
| 19 | CORRECTED | A render-less copy recurses; open items 8 and 9 added. |
| Hooks | CORRECTED | The load-steps row names gate function sub_828AD300; the second acknowledgement site was added. |
| Assumption 0x826708C8 | CORRECTED | It dereferences its argument (0x826708C8), then yields (0 ms) or sleeps (0x83067720). |

No claim was removed.
