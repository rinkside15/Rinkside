# S2/A3: frames-first spectating from the replay stream (static)

Static reading of the dumped game image; nothing was run. All addresses are guest addresses.

Names used below: `M` is the ReplayModule *0x83C31E9C (the same object as the service *0x83B6DDE8); `H` is its ReplayHeap at M+0x4430; `cam` is the NHLCameras object *0x83B6DD00; `G` is *0x83C1E89C; `AD` is 0x83C87508; `BaseGame` is *0x83BFE998.

Confidence: (high) read directly in the code; (medium) inferred from code paths; (low) a guess. This note builds on digest-2a (replay, lag), r8-feeder-seam and a8-camera-gating. Findings 11 and 12 correct digest-2a R8 and facts.md §10. Finding 19 corrects digest-2a R3's single 32 ms frame length. An adversarial verification pass edited this note; see the table at the end.

## Question

S1, S2 and A3 for frames-first spectating, where a spectator's copy draws frames recorded by a referee copy instead of simulating:

1. The replay module's live frame stream: the format of each frame and the 8-frame delta buckets; the crowd, bench and face pointer sections and what they point to; the playback path that live display uses, including SetLagParams 0x8335CE88.
2. Feeding frames recorded on one copy into another copy's playback: the injection point, the pointers to remap or disable, and how keyframes work.
3. What a spectator copy must have loaded (the same teams, arena and roster), and whether a client can load a match already in progress through the join path the relay allows since 1448ff3.
4. Where the HUD and scoreboard read from during playback, and how to feed them referee data.

## Answer

- **Format.** A frame is the five replay objects' Save output in list order, cut into 15 named sections (Data0, Misc, Crowd ×5, Bipeds, FaceAnim, Bench ×5, END); the section sizes live in the bucket index, not in the bytes.
- **Buckets.** A bucket holds 8 frames: one raw, then 7 chained deltas. (corrected) The stream restarts only at the first FACEOFF after game start and on the rematch path; otherwise the frame index runs on across stoppages for the whole game.
- **Playback.** It runs on the render thread from wall-clock time: the newest frame minus a lag that a proportional controller holds near the SetLagParams target. Cameras and the renderer read only playback outputs, so a spectator's own camera follows injected frames.
- **Injection.** On the render thread, just before PlaybackUpdate: call the stock ReplayHeap::RecordFrame under the replay lock, with a one-object list whose hooked Save writes the received raw frame, and with compression off. Never call the heap mode switch on the spectator (corrected). A frame is a full snapshot, so a joiner needs only 3 frames plus the lag.
- **Pointers.** Crowd, bench and face entries hold raw guest pointers that Load writes through: crowd under replay or NIS cameras only; bench and face also on frames recorded during a cut-in camera. Remap by index: crowd i → word i of *(G+0x1C0); slot s → *(B[s]+0x50), B being the 44-word biped table 0x83C1D318.
- **A3.** The spectator needs the same build, flags, match setup and 44-slot roster, plus a local match held still in GAME_ON with SimState 0 or 1.
- **Joining in progress.** Blaze and the relay accept a late joiner, but the game's setup exchange happens only before StartMatch and nothing stores it, so the server must keep and replay it (untested).
- **HUD.** Frames carry only a 20-byte game-state block. Clock and period are sim fields (AD+0x1AA/+0x1B0/+0x1B4/+0xC9): write the referee's values there, or substitute the scoreboard text at RinkSide's existing text hooks.

## Findings

### Frame format (S1)

1. **When frames are recorded.** The ReplayModule B-tick update sub_83371880 calls ReplayModule::RecordFrame sub_833678E8 when sub_8335D138 is true: the SITCOM state (*0x83C1D220) is 3-7 or 0xC-0xD (0x8330CB90), or at most one frame exists, and BaseGame+0x2C is 0 or 1 (the debug string 0x820156B0 names this field "SimState"). Otherwise it calls INhlPresentationReplay vfn 0x2C. By the SITCOM table 0x83AA5B20:
   - recorded: FACEOFF, GAME_ON, GOOF_OFF, PREFIGHT, FIGHT, PRACTICE_GOOFOFF, TUTORIAL_GOOFOFF;
   - not recorded: PRE_GAME, PRE_FACEOFF, SYNCHING, POSTFIGHT, DONE, STORYTELLER, NISVIEWER. (high)
   - (added) Before any of this, the update returns early when BaseGame+0x38 == 5 (0x83371990-0x8337199C). Then nothing is recorded and no sound is posted. (high)
2. **The record call.** sub_833678E8 takes the replay lock (0x82FEC158, critical section 0x83BFEAE0), increments M+0x43D8 and calls ReplayHeap::RecordFrame sub_82D639A8 with the key {M+0x43D8, 0.0} and the object list M+0x444C. RecordFrame:
   - closes a bucket at 8 entries;
   - sets the write cursor *0x83BE3784 (sub_82D61868) and the frame start *0x83BE3780;
   - calls each object's vfn 4 (Save), then appends "END" and copies the 200-byte section table 0x83BE37B8 into the entry;
   - stores the frame raw (a bucket's first entry, or whenever byte H+0x629 is 0), or hands it to the packer (sub_82D61E50).

   Callback slots *0x83BE378C (before) and *0x83BE377C (after) are called when non-null. (corrected) The heap constructor sub_82D634A0 stores 0 into both (0x82D63630/0x82D63634), and the scan found no other writer. Seek and Load also call them. (high)

   (added) Before RecordFrame, sub_833678E8 also points PuckReplayObject+0x24 at M+0x24F0 and +0x20 at *(M+0xE4), and BipedsReplayObject+0xD4 at M+0x2810. It sets M+0x442C to the input sub-frame index + 1 (0x83367900-0x83367960). Puck Load writes through +0x24 (sub_83371658), and Bipeds Load through +0xD4. (high)
3. **The object list.** All five objects pass group key 0 to the base constructor sub_82D61348, so the list order is the registration order in sub_83374920 (0x83374C04-0x83374E00), and Load walks the same list. (corrected) On AI0's sub-state 4 path (game start and rematch, 0x8340A73C), not at every faceoff, sub_835EED10 unregisters, rebuilds and re-registers DynamicItemsManager, so it stays last. (high)

   | # | Object | vtable | Save | Load | Bytes |
   |---|---|---|---|---|---|
   | 1 | PresentationReplayInterface (only if *0x83B6DCB4 exists) | 0x820D3634 | sub_82E48410 | sub_82E48480 | 0x390 |
   | 2 | PuckReplayObject (M+0x4438) | 0x821ECCB4 | 0x83367650 | 0x83373958 | 0x2C0 from *(M+0xE4) |
   | 3 | MiscReplayObjects (M+0x4444) | 0x821ECC90 | sub_8336E8A8 | sub_83373118 | about 5 KB + variable |
   | 4 | BipedsReplayObject (M+0x443C) | 0x821ED22C | sub_8336D470 | sub_8336DD80 | crowd, bipeds, face, bench |
   | 5 | DynamicItemsManager *0x83D0BBD8 | 0x822C467C | sub_835ECF88 | sub_835EC2A0 | variable (not traced) |
4. **Sections.** AddSection 0x82D61DB8 (→ 0x82D604C0) records the bytes written since the previous marker. Markers, in order:
   - "Data0" at the start of Misc Save, so Data0 = the PresentationReplay 0x390 bytes plus the puck 0x2C0;
   - "Misc" at the end of Misc Save;
   - "Crowd" after crowd entries 3, 6, 9, 12 and 15; then "Bipeds" and "FaceAnim";
   - "Bench" after slots 7, 14, 27, 35 and 43;
   - "END", added by RecordFrame (0x82D63BFC), covering DynamicItems.

   That uses 15 of the table's 16 slots. The table lives in the bucket entry (+0xC), so the frame bytes alone do not say where sections start. The packer and decoder use it to code each section against the same section of the previous frame (sub_82D61E50 and sub_82D61F90 both copy the two tables). (high)
5. **Misc contents**, in order, 4-byte aligned:
   - 0xE8 bytes of the UIN block 0x83CC6518;
   - camera: cam+0x3C (the cut-in camera's age, -1 when none), vfn 0x120, cam+0x44, a 64-byte matrix (vfn 0x12C) and 16 bytes (vfn 0x138);
   - 4 × 48 bytes from the buffers *(M+0xFC), *(M+0x104), *(M+0xEC), *(M+0xF4); then from *(G+0x188) (4), *(G+0x18C) (40), *(G+0x190) (4), *(G+0x194) (48);
   - 4 × 64 bytes of props when byte M+0x43A0 is set; 12 bytes from +0xC4 of each of the objects at M+0x43A8 and M+0x43AC; 48 bytes from sub_82E3F478;
   - the 20-byte game-state block (M vfn 0x74 = M+0x4130, filled each B tick by sub_8335CC60);
   - ice-track data (*0x83B6DCD0 vfn 0x48, variable) and a fixed 4,004-byte sound block (sub_8336C058, which also empties the pending event list). (high)
6. **Bipeds block.** 44 records of 60 bytes in the slot order of the biped table 0x83C1D318 (state in the top 2 bits of word 0: 2 on ice, 1 bench), a 14-byte header at +0xA50 holding the on-ice count, then bones: count × (175 − *0x83C3DE40) × 14 bytes. It is copied from BipedSaveCmpJob's output *0x83C41AC8 when ready, otherwise built inline (0x8336D664-0x8336D7DC). (high)
7. **Buckets and codec.** A bucket (sub_82D62108) holds 8 index entries of 0xE4 bytes from +0x1C; frame data starts at +0x748. Each entry holds:
   - +0 packed size, +4 raw size, +8 a "do not interpolate across" flag, +0xC the section table;
   - +0xD4 the frame key, +0xDC the decode slot, +0xE0 the data pointer.

   Entry 0 is stored raw; entries 1-7 are packed against the previous entry by ReplayPackFrameJob. Reading any packed entry decodes the bucket's whole chain from entry 0 into one of two 7-slot sets (sub_82D62478 → sub_82D61F90, after waiting for the pack job, sub_8335D4B0); codec details per digest-2a R11. The +8 flag is set on the current and previous entries when the heap enters or leaves mode 2 (fights, sub_82D637B8); Seek steps over flagged entries. (high)

   (added) Mode 2 is more than a flag. Entering it saves the main bucket and cursor and switches to a temporary bucket. That bucket is an 8-slot sliding window of raw frames (sub_82D610B8), with H+0x629 = 0. Leaving it frees the temporary bucket, restores the main one and sets H+0x629 = 1 (0x82D6394C). Both switches set H+0x614 = 2, so the next two records are dropped (0x82D63818, 0x82D6391C). Fight frames therefore never stay in the main stream. (high)
8. **(corrected) The stream restarts once per game, not at every faceoff.** The ReplayModule reset sub_833751B8 holds 0x83C3D8D8 and the replay lock. It zeroes M+0x43D8, M+0x43E4 and byte M+0x4410, resets the heap (sub_82D62DD8, which also sets H+0x629 = 1 at 0x82D62E98) and the pinned clips, and clears 0x83C31DD2 (the "first frame loaded" byte, see finding 14). It has two callers:
   - FACEOFF enter (sub_8331E8A8, 0x8331EA88). It runs only while SitcomData (0x83C1D220)+0x24 bit 0x00200000 is clear; FACEOFF enter sets that bit (0x8331EA00-0x8331EA14). The only code that clears it is the game-start routine sub_83326018, which ANDs the word with 0x205FFFFF (0x83326088-0x8332610C). That routine is reached only through sub_833274E0 when AD+0x1B0 == 0. Milestones do not save the bit (digest-1a: SitcomData saves 9 bytes).
   - sub_8341CA80 (0x8341CCE4), on AI0's sub-state 4 path (0x8340A72C, game start and rematch). It is not the per-faceoff restore, which is sub_8337D6E0 → sub_83426430 → sub_8341C8C8 (f1-f2).

   So keys run on across stoppages for the whole game, and the heap's ring evicts the oldest buckets (sub_82D63688). Playback hides bipeds until frame 3 (finding 16) only after a reset. (high for the code; medium that sub_83326018 runs once per game)

### Pointer sections

9. **Crowd** (flag 0x83AB37AB). For each of 16 crowd objects (words 0-15 of the CrowdAnimManager *(G+0x1C0)), sub_835D7598 writes the object pointer, a u32 N+0x20 (N = obj+0xEC), 16 bytes from obj+0x100, 16 bytes from obj+0x110, and N bytes from *(obj+0x120). Save also queues a copy of each object's 0x740-byte pose matrices from *(obj+0xE8) into M vfn 0x78(i) = *(M+0x43BC) + i×0x740 (corrected: a buffer pointer, 0x83374F68), which is what live play draws. Load (0x8336DE50) uses the entries only when cam+0x1F7 is set and cam+0x1FB is clear; sub_835E72A0 then writes into the object at the recorded address. Otherwise it skips them. (high)
10. **Face** (flag 0x83AB37AA). For each slot whose record says on ice, sub_8332BB20 writes the pointer held at biped+0x50 (the biped's animation object), then a u32 n and n bytes from *(face+0x20), where face = *(ptr+0x1CB4) and n = face+0x14 (corrected wording). Load reads the pointer into BipedsReplayObject+0xC0 (corrected: not the biped) and, when cam+0x1F7 or GameModeFlags (0x83AC5F60)+5 is set, calls sub_83337800 on *(ptr+0x1CB4) (0x8336E350-0x8336E3A4). (high)
11. **Bench** (flag 0x83AB37A9). For each slot whose record says bench, sub_8332ABE0 writes the pointer held at biped+0x50 (obj below), a u32 L+0x20 (L = obj+0x7C), 16 bytes from obj+0x90, 16 bytes from obj+0xC0, and L bytes inline from obj+0xF0. Load queues one entry per bench slot. sub_8336CF98 writes through the pointer (sub_8333C810 stores into +0x80, +0xA0, +0xD0) only when cam+0x1F7 is set or byte 0x83C31DD1 is non-zero. Otherwise it copies the 0x2B80-byte pose captured locally at record time: *(M+0x43B8) + slot×0x2B80 (corrected: a buffer pointer), filled by Save at 0x8336D5F4 while cam vfn 0x258 is false. 0x83C31DD1 is 0 in the image and no code writes it. This corrects digest-2a R8 ("bench is dereferenced every update"). (high)
12. **When cam+0x1F7 is set.** The render-thread camera update (cam vfn 0x28, sub_83467E18) clears +0x1F4/+0x1F5/+0x1F7 every frame. It then sets +0x1F7 (0x83468124-0x83468184) in either of two cases:
    - vfn 0x258 is true: a replay or NIS camera that has not been killed (sub_83434240 true, sub_834343A0 false);
    - +0x1FB is set (0x83468078-0x834680EC): cam+0x1AC is set, the camera is neither a replay camera nor the fight camera, vfn 0x260 is false (added), and byte 0x83C475F4 is clear.

    (added) Both cases are skipped when vfn 0x25C (sub_834343A0, the kill test) is true; then only +0x1F4 is set (0x83468124-0x83468130).

    cam+0x1AC (vfn 0x1C4) is written only by the camera init and by Misc Load (0x833733B8, 0x833733F0). Misc Load sets it to 1 when both frames carry a cut-in age ≥ 0 and it has restored the recorded camera, otherwise to 0. So in live play crowd pointers are used only under replay or NIS cameras; bench and face pointers are also used on frames recorded during a cut-in (pre-faceoff camera, fight cuts, goof-off cuts). (medium: a scan of vfn 0x1C4 calls can miss callers)

### Playback and lag (S1)

13. **Call site.** Each render frame the render task sub_8361D068, gated by byte 0x83BFE993 (0x82FEC148), runs cam vfn 0x28 (0x8361D1A0), then M vfn 0x30(1) = PlaybackUpdate sub_83367988 (0x8361D1D8), then cam vfn 0x2C. PlaybackUpdate does nothing while 0x83C31DD3 is set; only teardown sets it (sub_8335CCC8). (high)
14. **Position control.** PlaybackUpdate holds critical section 0x83C3D8D8 and the replay lock. The newest frame is M+0x43D8.
    - If the SimState copy at M+0x4134 is not 0 or 1, it shows the newest frame and arms the snap flag M+0x43F0 (added; 0x83367B94). That copy is the local value; sub_8335CC60 writes it only in B ticks.
    - (added) On the first update after a reset with at least one frame, it seeks and loads the newest frame once (sub_82D62FB8) and sets 0x83C31DD2 (0x83367A60-0x83367ABC).
    - Otherwise the position advances by dt / frame length plus correction × dt. dt is a 3-sample average of the render frame time in ns (M vfn 0x1C = 0x8335CF60, clamped to 1-100 ms). The frame length is *0x83AB3930 in ns (sub_8335B528, from sub_833FC980).
    - The position is clamped to the newest frame and to newest − max lag. Every timer window (timer 0x83BF9220, +8) the correction M+0x4400 becomes clamp(min lag seen − target, ±step). A one-shot flag M+0x43F0 snaps to newest − target.
    - A = floor(position), t = the fraction; t = 0 shows A−1 with t = 1. (high; window length: medium)
15. **Seek, decode, load.** sub_82D62500 finds the latest entry with key ≤ A and the one after it, stepping over flagged entries. It decodes both (sub_82D62478) into *0x83BE37AC and *0x83BE3880, and sets t at *0x83BE3778. sub_82D618C0 then calls each object's vfn 8 Load(&A, &B, t) in list order with shared cursors. Load is positional and reads local state to know what follows: the flags 0x83AB37A9/AA/AB, the props byte M+0x43A0 and *0x83C3DE40. The lengths of individual crowd, face and bench entries are self-describing. (high)
16. **Hide rules.** (corrected) The 44 per-slot state words (M+0x281C + i×0x90, set from each record's top 2 bits by sub_8336DA50; 0 hides the slot) are zeroed in these cases (0x83367DC0-0x83367F28):
    - A ≤ 2, the newest frame is 0, there is no heap, or byte M+0x4410 is set;
    - cam+0x28 with no replay or fight camera;
    - bit 3 of sub_834C2570()+0x3EC together with 0x83C476A7;
    - SimState 3 with cam vfn 0x230 and SitcomData+0x34 == 0 (added).

    A per-slot filter through IMarketingEditor (*0x83B6DD68 vfn 0x1C/0x20) is inert in retail. Otherwise visibility, and on-ice versus bench, come from the frame records (sub_8336DA50), not from the local biped table. (high)
17. **The display follows playback, cameras included.** Playback outputs: puck M+0x24F0 (vfn 0x40), nets M+0x27B0 (vfn 0x44), per-slot render state M+0x2810 + i×0x90 (vfn 0x48), UIN block M+0x4158 (vfn 0x70), the local game-state block M+0x4130 (vfn 0x74) and the played-back one at M+0x4144. CameraReplayInterface (*0x83C927AC, vtable 0x8222F2B8) forwards camera queries to these outputs; for example 0x83439088 calls vfn 0x40 and 0x83438D78 calls vfn 0x48. (corrected) About 78 functions in 0x8340-0x8346 reference that global, not about 40. A spectator's gameplay camera therefore follows the injected puck and players. A recorded camera is applied (cam vfn 0x130) only on frames that carry a live cut-in.

    (added) On a held copy the sim-thread camera drivers do not run (AI0 vfn 0x30 and vfn 0x64, AI1 vfn 0x34; digest-3). Only the render-thread updates do (cam vfn 0x28/0x2C). So the main camera never changes on its own; only recorded cut-ins change the view. (high for the forwarding; medium that every gameplay camera uses it)
18. **Side state carried in frames.** Misc Load copies frame A's UIN block into M+0x4158 and its game-state block into M+0x4144, fills the rink fields M+0x4240-0x429F and the props M+0x42A0-0x439F (corrected range; 0x83373504-0x8337378C), and writes interpolated positions into the local objects at M+0x43A8/+0x43AC. Sound events are decoded into the AudioReplayEventInterface (M+0x4448, sub_83372B10) but posted only by sub_83370BD0, which runs from the B-tick update (0x83371A38). A copy whose sim does not tick never posts them. (high)
19. **Lag parameters.** SetLagParams 0x8335CE88 stores the target, max and step at M+0x43F4/+0x43F8/+0x43FC; the constructor defaults are 0.0, 2.0 and 0.3 (0x83374E58-0x83374E68). Its only caller, sub_8313AE00, passes (lag, lag + 2.0, 4.0), lag 0.25-3.5 frames, and can set the snap flag. *0x83AB3930 is read only by PlaybackUpdate.

    (corrected) Its value is set at runtime by sub_833FC980, and the image's 32,000,000 is only the initial value:
    - 33 ms when CommAPI vfn 0x2C is true (0x833FC9D8-0x833FCA04). That is online with INHLOnlineState mode 3, 5, 7, 8, 9 or 10 (0x8313D450), i.e. the relay team modes.
    - 2 × int(1000 / 60) = 32 ms otherwise online.
    - 1000 / rate ms offline.

    Against 30 records per second, 33 ms runs the playhead about 1% fast and needs a step of at least 0.3 frames/s, exactly the default. 32 ms runs it 4% fast and needs at least 1.25. The online code's 4.0 covers both. sub_8335CE28 (called from the script end sub_834D2630) also holds playback until the stream is max lag frames past the point where the hold began. (added) It holds only while the local SimState copy is 1, for at most about 60 render frames (0x833679F8-0x83367A58). (high)

### Injection (S2)

20. **Capture on the referee.** Wrap sub_833678E8. After the original returns, and only if the skip counter H+0x614 was 0 before the call (otherwise RecordFrame dropped the frame; H+0x600 does not count fight-mode frames), read: index = M+0x43D8; entry = *(H+0x604); raw size = entry+4; section table = entry+0xC; bytes = [*0x83BE3780, *0x83BE3780 + size). With compression on, a non-key frame's bytes sit in a staging slot. (corrected reason) Staging slots rotate among 7 and are handed out again only by a later record (0x82D60568). The packer and decoder read them but never write them. So the bytes stay intact at least until the next record. Also send the referee's frame index, a marker on each reset (wrap sub_833751B8) and one on each mode-2 switch (sub_82D637B8). (medium)
21. **Injection on the spectator.** Wrap PlaybackUpdate sub_83367988. Before calling the original, drain the received frames in order:
    - on a reset marker, call sub_833751B8 and clear H+0x629 again;
    - otherwise take the replay lock, increment M+0x43D8 and call the stock sub_82D639A8(H, L, &{M+0x43D8, 0.0}).

    L is a one-object guest list, not the module's list. It holds a 0x20-byte guest clone of a replay object (the Misc vtable, group key 0, list links). The clone's Save (sub_8336E8A8) is hooked: for the clone only, it copies the received frame from Data0 through the end of Bench, writes the 14 section entries straight into 0x83BE37B8, and appends the END bytes; RecordFrame then adds the END marker itself. With H+0x629 = 0 nothing is packed and no job runs. After the original PlaybackUpdate, call sub_83370BD0(*(M+0x4448)) to post the frames' sound events. (medium: calling these guest functions from the render thread is unproven)

    (added) Four more rules:
    - Do the pointer setup of sub_833678E8 (finding 2) once, or make sure the copy recorded at least one local frame before the hold.
    - Use the referee's frame index as the key, not a local counter. RecordFrame drops records while H+0x614 > 0, so referee keys have gaps, and the interpolation factor uses the key difference (0x82D617C0).
    - Never call sub_82D637B8 on the spectator: it would drop two injected frames and, when mode 2 is left, turn compression back on (finding 7). On a mode-2 marker, set the +8 flag on the two newest entries directly.
    - With compression off nothing reads the section table; only the packer and decoder do (sub_82D60AC8, sub_82D61E50, sub_82D61F90). Writing the 14 entries is therefore optional.
22. **Keyframes.** The engine's 8-frame chained buckets are a storage codec: one lost or late packed frame breaks up to 7 frames (digest-2a), so do not ship packed frames. Ship raw frames with their section sizes and index, compressed on the host (for example zstd, optionally against the previous frame), over an ordered, reliable stream; then any frame can start a joiner. The spectator stores frames raw and builds its own buckets. Raw frames are capped at 60,000 bytes, and 8 fit the 483,328-byte bucket allocation. (medium)
23. **Pointer remap.** Before calling RecordFrame, rewrite each pointer by position: crowd entry i → word i of the spectator's *(G+0x1C0); face entries (on-ice slot order) and bench entries (bench slot order), taken from the top bits of the frame's own records → *(B[s]+0x50), the value the spectator's own slot-s biped holds at +0x50. The section sizes locate Crowd, Bipeds, FaceAnim and Bench. Remapping makes the existing replay paths safe in every camera mode. Disabling instead means clearing the three flags on both copies (the format is positional), which also stops the referee's live crowd and bench pose capture (findings 9 and 11). (high for the layout; medium for "safe")

### A3: what the spectator must have loaded

24. **Format identity.** The same build and tunables: the same object list (whether the PresentationReplay service exists), the flags 0x83AB37A9/AA/AB (all 1 in the image), the props byte M+0x43A0, the excluded-bone count *0x83C3DE40 (computed from bone names by sub_8335B550), the frame length *0x83AB3930, and the same game type and rate (sub_833FC980). Any difference shifts every later byte. (high)

    - (corrected) 0x83AB392C (also 1) does not change the layout. It gates only a local copy of live on-ice poses under the first-person fight camera (Save 0x8336D908-0x8336D944, Load 0x8336E3E4-0x8336E43C). (high)
    - (added) The three flags can change at runtime. Lua-callable functions set and clear them: EnableBenchPlayers/DisableBenchPlayers, EnableCrowdAnims/DisableCrowdAnims and EnableFacialAnims/DisableFacialAnims. Their table is 0x83AB5A90-0x83AB5AE0 and sub_827111C8 registers them as globals (LUA_GLOBALSINDEX). A script that calls one mid-match changes the referee's format mid-stream. (high for the table; medium for Lua)
25. **Scene identity.** Frames address everything by index: biped slot i (render state, record, bones), crowd object i, the puck and nets, props and sound-event ids. The spectator draws slot i with its own model, so it needs the same two teams and uniforms, the same 40 player slots with the same appearances and equipment, the same officials, and the same arena (crowd layout, props, ice track, audio). (high for the indexing; medium for this list)
26. **Local state while showing frames.** The copy needs the game-active byte 0x83BFE993 set, the replay module and heap built, and SimState (BaseGame+0x2C, copied to M+0x4134 by the B tick) at 0 or 1, or playback never lags behind the newest frame. It must also not record locally, or its own frames mix with the received ones. Proposal: let the copy reach GAME_ON past the pre-faceoff cut-in (a8), stop feeding records so its sim holds, reset the replay module, then inject. While held, nothing local moves: the HUD, crowd and bench pose capture, B-tick sound-effect posting (finding 18), commentary and arena effects. (medium)
27. **Joining a match in progress.**
    - Session side, a late join works. JoinGameAsync has no game-state check, and a lobby room's game list shows games in any state (GameManager.cs, the RoomId branch of Matches). The relay admits a late connection whose address is in the joining list: Dedicated.cs CreatePlayer sets MatchStartSequence to the next outgoing sequence, and 1448ff3 starts the player's grace at its join time with a 60 s load limit.
    - Game side, it does not. The online setup sends lineups and settings only in GameInterfaceOnline inner state 2, between type-8 ParallelSync barriers (r8 finding 19). The relay forwards that traffic live and keeps none of it. A relay slot would also make the copy an input source that starts its own sim from tick 0.
    - So a frames-first spectator must not take a relay slot. It needs (a) the setup traffic, stored by the match server and replayed to a slotless copy (the r8 preconditions), and (b) enough records to finish load steps 25-28 and reach GAME_ON (recorded ticks from Ready, or synthetic ones), then the hold of finding 26.
    - (corrected) "JoinInProgress" (0x820E2074) is entry 0 of a rule-name table at 0x83A57350. Two name getters index that table (0x82E673A8, 0x82E6A6A8). Nothing shows the game sending or honoring a join-in-progress rule. (high for the server facts; low that replaying setup traffic works)

### HUD and scoreboard (4)

28. **Frames carry no HUD.** The only game state in a frame is the 20-byte block from sub_8335CC60: the float *0x83AC8A24, SimState, a FACEOFF byte, sub_833FB2A8's byte, SitcomData+0x40 and the state age. Playback copies it into M+0x4144 for the cameras. Clock, score and period are not in it. (high)
29. **Sim fields.** The debug page sub_828A57F0 (format string 0x82015618) names these AD fields: +0xA8 tick, +0xAC seed, +0x1AA game clock in seconds, +0x1B0 period, +0x1B4 period number, +0xC9 clock stopped. sub_83485740 counts the clock down on the sim thread (AD+0x1AC is the sub-second counter) and posts an event each second; it skips this while GameModeFlags+5 or +0x16 is set. (high)
30. **Overlays.** Overlays are FE objects fed by messages from the game. A handler registered at 0x83BD0DE8 (sub_8377C588; StatOverlayMsg descriptor 0x8204877C) leads through sub_82A09D48 → sub_829BFE48 → sub_829BD408 to sub_829B96D0, which switches over 20 message kinds. Kind 2 formats a period and a time with sub_82965038 ("%d:%02d", counting from 1200 or 300 seconds). Where the running score-and-clock overlay reads its values was not traced. Its text is laid out by sub_825AF500 and drawn by sub_825AF628, which RinkSide already wraps for the live score (the scoreboard boxes are 70.5 units wide). (medium; low for which overlay shows the running clock)
31. **Feeding referee data.** The referee already has a scoreboard feed (live_score: teams, scores, period, clock). On a held spectator there are two options:
    - (a) Write the referee's clock, period, period number and clock-stopped flag into AD, and the score into the stats (location not traced), so every reader agrees, including the arena clock render (ShotClock, sub_8366BEE0; not traced).
    - (b) The held sim posts no overlay messages, and FE layouts change only when their text changes, so substitute the scoreboard boxes' text in the sub_825AF500 wrapper, keyed by the same box geometry the reader uses.

    (b) alone is enough for a first build. Goal, penalty and period callouts need the overlay messages or a spectator-side overlay. (medium)

## Hooks or design for the build

| Where | Address | Copy | Purpose |
|---|---|---|---|
| ReplayModule::RecordFrame | sub_833678E8 | referee | After the original: send {index, flags, 15 section sizes, raw bytes} |
| ReplayModule reset | sub_833751B8 | referee: log; spectator: call | Stream reset marker (corrected: first FACEOFF after game start, and the rematch path) |
| Heap mode switch | sub_82D637B8 | referee only | Discontinuity marker (mode 2 entered or left); the spectator sets entry+8 itself and never calls it |
| PlaybackUpdate | sub_83367988 | spectator | Before: drain, remap, RecordFrame with the referee's index as key. After: sub_83370BD0 |
| ReplayHeap::RecordFrame | sub_82D639A8 | spectator (call) | Stock storage of injected frames, between 0x82FEC158 and 0x82FEC168 |
| Misc Save | sub_8336E8A8 | spectator | For the clone object only: write the frame and the 0x83BE37B8 entries |
| Lag | M+0x43F4, +0x43F8, +0x43FC | spectator | Target about 4-6 frames, max at least target + 10, step 2-4 |
| Frame length | *0x83AB3930 | spectator | Set to the referee's real frame period (33,333,333 ns at 30/s); sub_833FC980 rewrites it at match setup |
| Compression | H+0x629 = 0 | spectator | Raw storage; clear again after each reset |
| Replay flags | 0x83AB37A9/AA/AB | both | Send the referee's values with each frame; the Lua toggles can change them |
| Bench source | byte 0x83C31DD1 = 1 | spectator | Bench poses from frames (remapped) in every camera |
| Crowd and face gates | 0x8336DE50-0x8336DE84, 0x8336E350-0x8336E378 | spectator patch | Crowd and faces from frames under gameplay cameras |
| Hold | stop records at GAME_ON; stall check at 0x8313ECEC | spectator | Sim held, no local frames, no stall UI |
| HUD | sub_825AF500 wrapper; AD fields | spectator | Referee scoreboard |

The Puck Save 0x83367650 and SetLagParams 0x8335CE88 have no .pdata entry: write their fields directly rather than hooking them by name.

## Open questions for runtime

1. What are the real frame sizes per section, and the compression ratio?
2. Does injecting through sub_82D639A8 from the render thread work (locks, guest context)? Does a held copy keep 0x83BFE993 set and SimState at 0 or 1, with no stall UI?
3. Is cam+0x1AC set on players' copies during pre-faceoff and fight cut-ins, and are bench and face pointers written through then? Log cam+0x1F7 and +0x1FB each frame.
4. With 0x83C31DD1 = 1 and the crowd and face gates forced, do crowd, bench and faces draw correctly after remapping?
5. What do the PresentationReplay elements in list +0xC2C show on a spectator? Their data comes from a local ring of 0x850-byte records indexed by the counter at frame offset +0x380 (sub_82E45800). Should the injector neutralize that counter?
6. Does DynamicItemsManager Save (sub_835ECF88) write pointers or indices?
7. Do the frames' sound events play when sub_83370BD0 runs on the render thread?
8. Can stored setup traffic bring a late, slotless copy through the barriers of GameInterfaceOnline state 2?
9. Which overlay shows the running clock and score, and does writing the AD fields refresh it?
10. What does *0x83AB3930 hold on a relay player (33 ms expected) and on the referee? How does the controller behave with step 4.0?
11. (added) Does any match script call the Lua flag toggles (DisableCrowdAnims and the others)? Log 0x83AB37A9/AA/AB each record.
12. (added) How often does sub_833751B8 run in a full match? Expected: once, at the opening faceoff.

## Assumptions

- The image is a title-screen dump. These runtime values are inferred, not observed: H+0x629 = 1 in live play, the timer window at 0x83BF9220, and the frame length *0x83AB3930. The callbacks 0x83BE378C/0x83BE377C are stored as 0 by the heap constructor.
- SITCOM names come from the table at 0x83AA5B20; "SimState" for BaseGame+0x2C comes from the debug string 0x820156B0.
- The referee runs the same build as the spectators and records normally.
- Spectators do not simulate; the HUD and stoppage scenes reach them through a side channel.
- Cross-references come from a heuristic scan; the vfn 0x1C4 and 0x83C31DD1 "no other writer" results can miss computed addresses.
- Scratch files are in `<scratchpad>\re\work\s2-a3`: the fx.sh extractor, and dumps of the Saves, the Loads, PlaybackUpdate, the render task, the module constructor and the overlay update. The verifier's dumps and scanners (SitcomData+0x24 bit clears, +0x1AC writers, buffer offsets) are in `<scratchpad>\re\work\s2-a3-verify`.

## Verification

Adversarial re-check against the image (and, for finding 27, the repo's Blaze and relay sources). Static only.

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 1 | Record gate and recorded SITCOM states | CONFIRMED + added | 0x8330CB90 returns 0 for states 3-7 and 0xC-0xD; sub_8335D138 logic; names at 0x83AA5B20; added the BaseGame+0x38 == 5 early return (0x8337199C) |
| 2 | RecordFrame steps; callbacks | CORRECTED + added | Steps at 0x82D63A7C-0x82D63CE0 confirmed; callbacks stored 0 (0x82D63630/34); pointer setup at 0x83367900-0x83367960 added |
| 3 | List order and table | CORRECTED | Keys 0 (r6 = 0 in all five ctors), tail append 0x82D63DD8, vtables and Save/Load confirmed; sub_835EED10's only caller is 0x8340A73C (sub-state 4), not each faceoff |
| 4 | 15 named sections | CONFIRMED | Markers at 0x8336E8D8, 0x8336ED38, 0x8336D5A4/5BC, 0x8336D7E8, 0x8336D96C, 0x8336DA1C/38, 0x82D63BFC; 0x82D604C0 |
| 5 | Misc contents | CONFIRMED | sub_8336E8A8 order; cam vfns 0x11C/0x120/0x124/0x12C/0x138 = +0x3C/+0x40/+0x44/+0x100/+0x190; sound block 0xFA4 |
| 6 | Bipeds block | CONFIRMED | 0xA5E = 44 × 60 + 14 (0x8336D6E0); state test 0x8336E1EC; job pointer 0x83C41AC8 |
| 7 | Buckets and codec | CONFIRMED + added | sub_82D62108; sub_82D62478; decoder 7 entries × 2 sets (0x82D62064, 0x82D62070); mode-2 temporary bucket added (sub_82D637B8, sub_82D610B8) |
| 8 | Stream restarts every faceoff | CORRECTED | Once-bit SitcomData+0x24 0x00200000 (0x8331EA00-14), cleared only by sub_83326018 (0x833260D4); sub_8341CA80 is the sub-state 4 path |
| 9 | Crowd entries and gate | CORRECTED (detail) | sub_835D7598; gate vfn 0x24C/0x244 = cam+0x1F7/+0x1FB; buffer is *(M+0x43BC) (0x83374F68) |
| 10 | Face entries and gate | CORRECTED (detail) | sub_8332BB20 reads *(face+0x20); pointer goes to BipedsReplayObject+0xC0 (0x8336E258); gate 0x8336E350-0x8336E378 |
| 11 | Bench uses local pose unless 0x83C31DD1 or cam+0x1F7 | CONFIRMED | sub_8336CF98 at 0x8336CFB0-0x8336D000; 0x83C31DD1 has one reference (a read) and image value 0 |
| 12 | When cam+0x1F7 is set | CONFIRMED + added | sub_83467E18 0x83468028-0x83468184; added vfn 0x25C and vfn 0x260 conditions; +0x1AC writers: init 0x834547F4, Misc Load 0x833733B8/0x833733F0 only |
| 13 | Render task call order | CONFIRMED | 0x8361D150, 0x8361D1A0, 0x8361D1D8, 0x8361D1EC; 0x83C31DD3 set only by sub_8335CCC8 |
| 14 | Position control | CONFIRMED + added | 0x83367BA0-0x83367D20; dt clamp 0x8335CF60; timer 0x82E54D08 → 0x83BF9220; snap arming and first-load added |
| 15 | Seek, decode, Load | CONFIRMED | sub_82D62500 (+8 handling 0x82D627A4-0x82D62834); sub_82D618C0 |
| 16 | Hide rules | CORRECTED (detail) | 0x83367DC0-0x83367F80; M+0x281C words are slot states (sub_8336DA50 +0xC); SitcomData+0x34 condition (0x8330C998) |
| 17 | Display follows playback | CORRECTED (count) + added | vtable 0x8222F2B8 slots 0xC/0x28; 78 functions reference *0x83C927AC |
| 18 | Side state and sound posting | CORRECTED (range) | Misc Load 0x83373118; sub_83370BD0 only caller 0x83371A38 |
| 19 | 32 ms length, 4% drift, step 0.3 too small | CORRECTED | sub_833FC980 0x833FC9D8-0x833FCA94; constants 16.5, 30.0, 2.0; CommAPI vfn 0x2C = online && mode in {3,5,7,8,9,10} (0x83146008, 0x8313D450) |
| 20 | Capture recipe | CORRECTED (reason) | entry+4 raw size in both paths; staging rotation 0x82D60568 |
| 21 | Injection recipe | UNVERIFIABLE + added | Static parts hold (raw path 0x82D63CAC, 0x82D62478 raw return); render-thread call untested; four rules added |
| 22 | Keyframes and sizes | CONFIRMED | Max frame 0xEA60 at 0x8289FC10; bucket = round-up-8K(8 × (60,000 + 0xE9)) = 483,328 (0x82D635E8-0x82D63610) |
| 23 | Pointer remap | CONFIRMED (layout) | Load paths 0x8336DE88, 0x8336E23C, 0x8336E688; "safe in every mode" stays medium |
| 24 | Format identity | CORRECTED + added | 0x83AB392C only gates local copies; Lua toggle table 0x83AB5A90-0x83AB5AE0 |
| 25 | Scene identity | CONFIRMED (indexing) | Slot loops over 0x83C1D318, crowd words of *(G+0x1C0); list is reasoning |
| 26 | Local state while showing frames | CONFIRMED (code) | 0x83367B60-0x83367B9C; 0x8361D150; hold proposal untested |
| 27 | Joining in progress | CONFIRMED + CORRECTED (selector) | GameManager.cs JoinGameAsync and Matches RoomId branch; Dedicated.cs CreatePlayer, LoadLimitMs 60000, start = max(match start, join); selector table 0x83A57350 |
| 28 | 20-byte game-state block | CONFIRMED | sub_8335CC60; only caller 0x833719F0 |
| 29 | AD fields and clock | CONFIRMED | Format 0x82015618 loads at 0x828A5998-0x828A59B0; sub_83485740 (also skips when 0x83403848() is true), called from AI0 |
| 30 | Overlay chain | CONFIRMED (chain) | 0x83BD0DB0+0x38 = 0x82A09D48 → sub_829BFE48 → sub_829BD408 → sub_829B96D0 (switch ≤ 0x13); "%d:%02d" in sub_82965038; RinkSide wraps sub_825AF500/sub_825AF628 |
| 31 | Feeding referee data | UNVERIFIABLE | Design reasoning; ShotClock string used by sub_8366BEE0 |
| H | Puck Save and SetLagParams lack .pdata | CONFIRMED | `func` finds no entry for 0x83367650, 0x83373958, 0x8335CE88 |
