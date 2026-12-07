# R4/R5: side effects of re-simulating ticks (static)

Static reading of the dumped NHL Legacy image. Nothing was run. Addresses are guest addresses. Builds on digest-3, d11-job-census, r9-alloc-census, a5-wallclock-readers, f1-f2-d10-faceoff and r8-feeder-seam; facts taken from the unverified s2-a3 note were re-read here. `M` is the ReplayModule `*0x83C31E9C`, `H` its ReplayHeap `M+0x4430`, `G` the SimulationContext `*0x83C1E89C`. "Re-sim" means re-running ticks after a restore; "live play" means sub-state 1, SITCOM GAME_ON. Scratch tools and dumps are in `<scratchpad>\re\work\resim` (sinks.py does a direct-call scan for imports, service getters and named sinks; s_*.txt and d_*.txt are its outputs).

## Question

R4 and R5: list everything a gameplay tick (A and B phases, plus the per-pass pre and post work) does besides changing sim memory, and say how each must be handled when the same ticks are re-run after a restore: suppress during re-sim, redo, or make the tick a barrier. Cover kernel calls and file IO, threads and jobs, network sends, SFX (recorded or posted directly), rumble, the replay recorder (index, buckets, decode cache, rewind), the per-tick netcode calls, sync records, telemetry, logging, achievements and the FE bridge. Give the plan's section 2.8 table with a hook for each row.

## Answer

- A live tick opens no sockets and sends nothing itself. It creates no thread, apart from the lazy first start of a file-system thread. Its only outputs outside sim memory are: presentation, audio, rumble, FE, achievement and telemetry calls, this copy's outgoing flag word, sync records, (added) the copy-out of GameTeam and GameStats to the FE roster store (finding 23), and file IO for presentation streaming and highlight saves.
- Suppress in re-sim: SFX, the crowd job, (added) crowd event reactions, commentary, audio pumps, rumble, overlays, achievements, telemetry, the FE bridge, (added) AI0's power-ring trigger, both B-tick modules, the recorder's A-tick half, and the per-tick netcode, audio and replay-counter calls.
- Redo: sim jobs (inline), allocations (arena), input staging, (added) the roster-store copies with the store captured, and the outgoing flag word, using an undo log.
- Barrier: stoppage entry (sub_83326280; corrected: also the 2-player desync rewind into SITCOM_Resynch at 0x83512970), script activity, AdaptivePlay disk loads and FE menu barriers.
- Live SFX are recorded into replay frames and become audible only through playback. Re-sim is therefore not silent by construction: drop sounds at the record call, (corrected) which is sub_83372A60, the one entry under both gates sub_82DBCA50 and sub_82DD8500.
- Do not rewind the replay recorder. It rewinds cleanly only inside the open 8-frame bucket, and the render thread reads its index every frame. Suppress it, and let the next live tick record the corrected state.
- Sync records are made inside AI0 (0x8337D7FC), not in the netcode calls, so they need their own hook.

## Findings

### Where the non-sim work sits

1. **Per-tick work outside the modules (high).** Each iteration of the tick loop in sub_828ADFD8 runs:
   - GameContainer::Tick (0x828AE148);
   - the replay hold-counter decrement: INhlReplayModule vfn 0x20 = 0x8335D118, called at 0x828AE164, on counter 0x83C31E98;
   - netcode sub_831489F8 (0x828AE170);
   - the local-input driver sub_83145AA0 (0x828AE178);
   - the audio update 0x82D8DA38 (0x828AE17C);
   - a counter at 0x839ACC38 (corrected: it also sets byte 0x83B6F618 on even counts above 4, 0x828AE1AC; no reader of either was found);
   - input staging sub_8360E988.

   Inside GameContainer::Tick, the FE bridge (IFeApi vfn 0x48, called at 0x82FEC7BC) runs on every tick, A and B. (added) On A ticks it also runs game vfn 0x18, sub_828A00E0. That acts only when the requested interface state game+0x4C (set through game vfn 4, 0x82F2BB20) differs from +0x48; it then calls the cameras, IFeApi vfn 0x24 and the replay hold-counter setter (vfn 0x24, 0x8335D100) (0x828A0110-0x828A01CC). Who calls game vfn 4 was not traced. Pre-pass and post-pass work runs once per pass, so a re-sim inside one pass does not repeat it. The only pass-level work a re-sim must redo per tick is input staging (sub_8360E7D8). The team-mode skip counter (pass object +0x1C, sub_828A0360) is 0 in live play.
2. **Kernel and XAM calls (high for the scan; medium for completeness, since virtual calls were not followed).** A direct-call scan was run from the six module updates, the game vfns, the FE bridge and the per-tick calls. It finds only:
   - critical sections: the replay lock 0x83BFEAE0, dispatcher locks and the audio-history lock;
   - job TLS and once-only CRT setup;
   - XamInputSetState (finding 12);
   - Sleep(1) and yield loops: the scripts' render handshake sub_834C2B20, and file waits;
   - XNotify and XMsg, in the audio update and in post-pass sub_828AA4C0;
   - file IO (finding 3).

   No socket call or time import is reached from the modules.
3. **File IO and streaming (high for the sites; medium for when they fire).**
   - **Bank streaming.** Every B tick, sub_834D50D8 calls the bank streamer poll sub_834C5CB0 (0x834D5128). The poll starts the next queued load through sub_834C5B38, then 'AntFile' sub_834C2078, then big-file open sub_82FEDCF8. It touches presentation state only.
   - **Highlight saves.** The B-tick replay update saves highlight clips to '\highlights.sav' through rw::core::filesys. (corrected) It calls sub_83371180 on every B tick (0x83371980). That function does nothing unless `*(0x83C31DD4)+0x157F0` is set (0x8337119C); +0x157F8 only marks a write in flight, gating the replay lock around the call (0x83371978) and the completion poll. The file name is set at load (sub_83374660). Medium.
   - **AdaptivePlay loads.** sub_8357AD60 reads play files into AI data. AI1 calls it at 0x8357BF88 when byte +0x919D of `*(G+0x1AC)` is set. (corrected) That byte's only setter, sub_83562650 (0x83562680), runs from the checker comparison sub_831417E0 inside the own-input build; sub_8357AD60 clears it (0x8357ADD0). The faceoff reset sub_8341CA80 (sub-state 4) also calls it, and match load does through sub_8357B0B0. None fires in predicted play.
   - (added) **ICE save path.** The script step reaches NtCreateFile by direct calls through a dev ICE save routine (sub_82693938, 'SAVING FAILED!'; sub_82699C90 builds an ICE source-data file name). Probably dead in retail; it sits under the suppressed B-tick presentation anyway.
   - **AdaptivePlay text dump.** sub_83579AC8 uses sprintf (sub_83076EA8). The NtWriteFile the scan reaches through it is CRT stream code that sprintf does not take (medium).
   - **Thread start.** The only thread creation a tick can reach is the lazy start of a file-system device thread (sub_82766E40 → sub_826717A0).
4. **Jobs (from d11; high).** Sim jobs are part of the tick. Presentation jobs follow their owners:
   - UpdateCrowdJob: kicked at 0x833A44A0, joined by sub_834301A8 at 0x8340A9AC;
   - BipedSaveCmpJob: kicked by sub_8335D1A8 from sub_8336EF00 at 0x8336EF74;
   - ReplayPackFrameJob: kicked in the B tick.

   sub_8335D1A8 does not wait for the previous job. If the recorder's B half is skipped but its A half is not, a second kick overwrites the handle at M+0x4480 before any join.

### Network and own input

5. **Sends happen outside the modules (high).**
   - sub_831489F8 runs the comm receive. Through sub_831423A0 → sub_83142320 → sub_83211438 → sub_8320F320, it also flushes the OnlineGame send list onto the 'osdk' stream.
   - sub_83145AA0 builds and sends this copy's input (sub_8313A930 at 0x83145AE4).
   - Sim code sends nothing directly in live play. Routed writes (sub_82C37508 → sub_832120B0) need routing flag 4, which only setup and online pauses set (r8 #19). The per-tick copy-out writes locally.
6. **Sim code writes this copy's outgoing flag word (high).** The word is NhlLocal+0x1C0+8×slot. 21 gameplay-band sites write it through 0x8360D630 (set) and 0x8360E4D8 (clear). Those that can fire in live play:
   - strategy and line-change requests: sub_833DD4E0 (0x833DD61C), sub_833E0F48 (0x833E0FBC, 0x833E0FF8) and LineChangeHUD (0x833C3E78, 0x833C3E84);
   - the wall-clock clear in sub_833BAFE8 (0x833BB094);
   - UIN (sub_83514868 at 0x835149F8);
   - the resynch clear (sub_835128C0 at 0x8351297C);
   - the whistle handler (0x8332630C).

   (corrected) FE code writes the same word in two places. Inside every tick, through the FE bridge: GameMenuManager vfn 4 → sub_829AE160 → sub_829EECD8 → sub_829EC898 (0x829EC910, 0x829EC938) and sub_829EC6A0 (0x829EC738, 0x829EC75C). Outside ticks: FE screens at 0x829x-0x82A8. The netcode band writes it too (flags 8 and 0x10000 in sub_8313AFA8; sub_83142DF0), inside the per-tick input build. After a re-sim, the next record must carry the corrected sim bits, and FE writes made during the window must survive.
7. **Sync records are recorded inside AI0 (high).**
   - **Call site.** The milestone driver sub_8337D6E0 (AI0, sub-states 0-2) calls IDesyncTracking vfn 0x1C at 0x8337D7FC. The service is `*0x83B6DD54` (getter 0x8289F5A0, created by sub_83216D68).
   - **Condition.** GameModeFlags+0x10 is set and the OnlineGame facade's vfn 0x1C (0x83149120, QueueManager+0x40) returns 0.
   - **Target.** Slot 0x1C of vtable 0x8217D150 is a thunk (0x83213AD0) to sub_83210970 on `*0x83C19FD8`.
   - **What it records.** The function counts in-play calls at +0x3C0C. Every 10th call computes the sync value (sub_83557E38) and queues a record (sub_8320EDB0 at 0x83210A24), which the next sent input carries.
   - **Resynch.** When a valid slot carries flag 8, AI1's sub_835128C0 calls vfn 0x18 (sub_832107A0), which clears both sync queues.
   - So skipping the netcode calls does not stop sync records.

### Sound

8. **Gameplay SFX go to a record-or-play gate (high for the code; medium that it covers every gameplay SFX).**
   - **The gate.** The SfxEventHandler's 58 call sites in 0x82DB-0x82DC end in sub_82DBCA50. If the replay record predicate sub_8335D138 holds, the event is recorded (sub_83372A60 at 0x82DBCAB4) into the AudioReplayEventInterface `*(M+0x4448)` instead of playing. Otherwise it plays at once (sub_82DBA220 at 0x82DBCADC).
   - **When the predicate holds.** SITCOM state is FACEOFF, GAME_ON, GOOF_OFF, a fight state or a practice state (or at most one frame exists), and SimState is 0 or 1.
   - **Second family.** sub_82DD8500 records through sub_82DCD228, except in FIGHT, where it plays directly (sub_82DD7838).
   - (added) **One record entry.** sub_83372A60 has exactly two callers, 0x82DBCAB4 and sub_82DCD228 (0x82DCD280), so one hook there drops recording for both families. The play leaves have no other direct callers: sub_82DBA220 ← gate 1 and the SfxSystem replay listener; sub_82DD7838 ← gate 2, the CrowdsSystem replay listener (finding 9) and the crowd script-tag listener (finding 11).
   - **Delivery is synchronous.** The blackboard post sub_82756448 calls every subscriber under the dispatcher lock. AudioModule's constructor attaches its immediate dispatcher to the game blackboard (0x8346658C).
9. **Recorded SFX play from playback (high).**
   - sub_83372A60 stamps each event with id = (short)H+0x40, the index of the last recorded frame (0x83372AB4-0x83372AC4).
   - The next frame's Misc Save writes the pending list into the 4,004-byte sound block and empties it (sub_8336C058 at 0x8336ECFC).
   - On the render thread, Misc Load (sub_83372B10) queues each event whose id is not yet in a 5-entry played-id ring at +0x1F80 (capacity set at 0x83370BAC).
   - The next B tick posts the queue (sub_83370BD0 at 0x83371A38) as 'AudioReplay::ReplaySfxEvent' to `*(*0x83BFE994)+0x10`.
   - The SfxSystem listener (vtable 0x820C2CAC, sub_82DBCDE0) then plays it with sub_82DBA220. (added) Second-family events come back the same way: the CrowdsSystem listener (ctor sub_82DEA368, vtable 0x820C8ACC, sub_82DE4390) takes the same message and plays type-1 events with sub_82DD7838. The post is skipped while game+0x38 is 5 (0x83371998).

   Live SFX therefore trail the display and are deduplicated per frame id.
10. **Re-sim is not silent by construction (high).** Handlers run in re-sim exactly as live.
    - If frames are re-recorded, re-sim events play when playback reaches them.
    - If recording is skipped, they stay pending, the next live frame carries them, and the ring sees a new id. Each repeated sound plays twice.
    - Dropping events at both gates while re-simulating avoids both cases. The cost: sounds that exist only in the corrected part of the window are lost.
11. **Crowd, commentary and audio pumps are direct (medium).**
    - **Crowd.** Crowd sound comes from the crowd job: sub_83430138 → sub_83355E60 → sub_835E7140 → sub_835E2630, using CrowdService `*0x83B6DDB0`.
    - (added) **Crowd event reactions.** CrowdsEventHandler (ctor sub_82DCC1A8) holds 42 listeners (vtables 0x820C97A4-0x820C99C0) for Audio::Event::* (goal, shot, check, whistle and others) and CrowdAudioScriptTagEvent. Audio translators post the Audio events on the game blackboard from GameEvents, inside the tick (GameEvent::Check → sub_82DE4638 → sub_82DD9B70 posts Audio::Event::CheckEvent). The handlers set crowd-audio parameters (GoalEvent → sub_82DD5988); the script-tag one plays directly (sub_82DE93E0 → sub_82DE5C70 → sub_82DD7838). None passes the record gate, so re-sim repeats them. Medium.
    - **Commentary listeners.** sub_834C39A0, called from the AI event handler's attach sub_8348C790, registers them on the game-event bus at load. It skips registration when GameModeFlags+0x16 is set or the online mode is 7, 8 or 9 (CommAPI vfn 0x34 → INHLOnlineState vfn 0x3C).
    - **Other direct audio.** Scripts call SpeechService `*0x83B6DDBC` (vtable 0x820B9004). (corrected) The script item sub_834361F8 calls SfxService vfn 0x18 (0x83436268); its vfn 0x24 call is on Render::Transition `*0x83B6DCD8`.
    - **Pumps.** AudioModule's update sub_83430B08 only calls SystemService vfn 0x18. (corrected) 0x82D8DA38 → sub_82D8D440 runs the whole AudioControl frame under its lock (SFX, crowd and speech systems as well as music and system notifications), using a wall-clock frame index.
    - Service names come from the allocation names in sub_82D8DA70; the svcmap names are shifted by one.

### Rumble

12. **Rumble is a direct XAM call (high).**
    - **Start.** (corrected) 24 call sites in 17 gameplay functions (hits, fights, UIN) call the player rumble request sub_834F6640, the only caller of sub_83512FC0 (0x834F66D4), which calls sub_8360D670. That function ignores remote codes (bits 8-15 non-zero) and acts only if ControllerSettings flag 0x20 is set. It then starts a timed vibration: sub_8360C698 → sub_82896CD8 → the XamInputSetState wrapper sub_83067B20.
    - **Stop.** sub_8360C768 stops it. It is called from AI0's fight code (sub_833CA378 via 0x8360D6D8) and from the local input builder sub_8360FCD8 (0x8360FD50).
    - The vibration state lives in NhlLocalInputSystem, outside the sim.

### Replay recorder

13. **Writes per tick (high).**
    - **A tick.** AI1's post-update ends in sub_8336EF00 (0x83402C44). It copies poses and records into staging (sub_8336CDA8, sub_833681A0) and kicks BipedSaveCmpJob.
    - **B tick.** sub_83371880 fills the game-state block (sub_8335CC60). If sub_8335D138 holds, it calls sub_833678E8. Under the replay lock, that increments M+0x43D8, sets M+0x442C, and calls sub_82D639A8.
    - **sub_82D639A8 (ReplayHeap::RecordFrame).** It waits for the pack job, then writes:
      - H+0x40 = frame index (0x82D63A74), H+0x600, H+0x604 and H+0x608;
      - the cursors `*0x83BE3780` and `*0x83BE3784`, and the section table 0x83BE37B8;
      - the open bucket's entry and its count at bucket+0x14;
      - the frame itself, stored raw or handed to the packer sub_82D61E50, which sets entry+0xDC and starts ReplayPackFrameJob.
    - **Bucket close.** At 8 entries it closes the bucket: it trims the tail into the heap's own free list (sub_82D62AE0, list H+0x62C, with headers inside the ring), takes a new bucket and may evict old ones (sub_82D63688 → sub_82D63280, sub_82D631A8).
14. **Decode cache (high).** Playback decodes a packed entry by decoding its whole bucket into one of two 7-slot sets (sub_82D62478 → sub_82D61F90). entry+0xDC points at the entry's slot, and the slot holds a back-pointer. Reusing a slot clears the old owner's +0xDC (0x82D61FF4). The packer kick gives a re-recorded entry a fresh +0xDC.
15. **Rewind is clean only inside the open bucket (medium-high).**
    - **Within the open bucket.** Drain the pack job (0x8335D4B0). Then restore M+0x43D8, H+0x40, H+0x600, H+0x604/0x608, bucket+0x14 and the pending sound list (M+0x4448 → +0xC..+0x14), and clear +0xDC on the dropped entries. (corrected) That list is incomplete: sub_82D639A8 also moves the ring cursors `*0x83BE3780`/`*0x83BE3784` and the current section `*0x83BE3794`, rebuilds the section table 0x83BE37B8, and updates H+0x2C/+0x30 (size bounds), 32 region counters at H+0x6C (stride 0x2C, 0x82D63D1C-0x82D63D8C) and the skip counter H+0x614 (0x82D639F8). A rewind must restore those too.
    - **Across a bucket close.** That also needs the free-list nodes written inside the 22 MB ring, and any evicted buckets.
    - **Visibility.** PlaybackUpdate reads M+0x43D8 on the render thread under the same lock every frame (0x83367A90, 0x83367A94). A lowered index makes the display jump back unless the lock is held for the whole re-sim.
16. **Suppress instead of rewind (medium-high).** Skip sub_8336EF00 in re-simulated A ticks, and the ReplayModule update in re-simulated B ticks. The index stays monotonic, and the next live tick records the corrected state. Playback then interpolates across the correction: the plan's accepted "pop".

    Costs:
    - stored replays keep the frames as they were displayed;
    - event-history entries created in re-sim carry the last recorded index (sub_833C59D8 reads H+0x40). R9 X6 already masks that stamp.

### FE bridge and other services

17. **FE bridge (high for the calls; medium for live-play effects).** sub_829978F8 runs two things.
    - **SimHarness state machine** sub_82996CD8 on `*0x83BCE340`:
      - posts Flash events 'SimReturnToGamePlay', 'SimUpdateComplete' and 'SimGameComplete';
      - writes game +0x30/+0x38/+0x3C only in its state 4 with sub-state 5;
      - can draw CRT rand on the sim thread (sub_82977CA0 → sub_82A57670);
      - (added) in that same state-4, sub-state-5 branch, calls SimFacade vfn 0x20 (sub_833761F8) and sub_8330CF18, which posts whistle reason 0x14 through sub_83481038 when game+0x38 is 5 (0x8330CF68);
      - (added) every tick, reads the SimFacade request word 0x83C31EB0 (vfn 0x18); when one is pending, vfn 0x54/0x58 post 'GameEvent::BeAPro_COACH_FEEDBACK' and telemetry, and vfn 0x4C clears it.
    - **GameMenuManager** (`*0x83BD29B8`, vtable 0x8204DB9C) vfn 4 = sub_829ECEF0:
      - writes menu flags into the outgoing flag word;
      - controls user instant replay (sub_829AE160);
      - patches milestone fields behind the per-team input flags 0x1000/0x2000 (f1 #9).

    Its inputs are FE state, which no restore rewinds.
18. **Overlays, achievements and telemetry (high for the sites; medium for the effects).**
    - **Overlays** (OverlayManager `*0x83B6DCA0`):
      - vfn 0x18/0x1C/0x20 from UIN sub_8351E798;
      - vfn 0x24 from the sub-state latch sub_82E268C0, only when a change is requested;
      - OverlayEvent::* messages from AI0's fight code sub_833E0098.
    - **Achievements** (`*0x83B6DCA4`): vfn 0x20 is sub_82957848. It acts for the local controller only, then calls vfn 0x18 (sub_82965720, which updates award state and telemetry). Eight gameplay functions call it, e.g. sub_833C8F10 with id 0x17 at 0x833C9420.
    - **Telemetry** (INhlTelemetry `*0x83B6DD0C`, (corrected) registered by sub_8314D628 at 0x8314D6E0; sub_8314AFF0 unregisters it): vfn 0x20 FourCC events from about 20 gameplay-band functions, e.g. sub_833DDFA8 (0x833DE2C0), sub_8338EAF8, sub_8357B190 and sub_834D2630.
    - **Xbox Live event handler.** It listens for GameEvent::GoalAwarded, EndPeriod and EndShootout. It is attached at load: sub_8289F9E0 → sub_828A3B98. (corrected) The vtables 0x82014D68, 0x82014D8C and 0x82014DB0 are generic callback listeners, reused by six more GoalAwarded/EndPeriod listeners (static constructors such as sub_837B7F88). The Live instances are built by sub_8373F470, sub_8373F4D8 and sub_8373F540; their callbacks 0x828A75C0, 0x828A7700 and 0x828A7828 start XMsg requests. All fire only at stoppages.
    - src/ has no achievement or telemetry handler.
19. **Logging is in memory or rare (high).**
    - The serializer's section trace (sub_82E28B78) writes only when the archive's +0x10 byte is set.
    - The debug print sub_83076D88 is reached only on allocation failure or from the job helper's rate-limited warning.
    - DbgPrint is not reached.
20. **Render signal (high).** sub_8345AA48 is Trigger::Signal: it sets a threaded trigger's flag, or runs a threadless trigger inline. The render signal is only the post-pass call at 0x828AE1F4, which fires once per pass. The mSimTrigger fire (sub_82E267F8 at 0x82E26850) runs the modules through the same function, so do not hook the function itself.
21. **Barriers come from stoppage entry and scripts (medium).**
    - **Stoppage entry.** Whistles go through the whistle handler sub_83326280 (f1 #2). It has 19 direct callers; the rule post sub_83481038 (25 callers) reaches it from puck rules (sub_83504810) and from AI0's clock post (0x8340A960). It clears own flags, calls IFeApi, LineChanger and SimEventAdaptor, and leads to the goal and period events of finding 18.
    - (corrected) **Second exit from GAME_ON.** UIN_CheckForResync sub_835128C0 (AI1, 0x83402D8C) calls SITCOM_Resynch sub_8330C920 at 0x83512970, which enters FACEOFF directly (0x8330C97C). It fires when any valid slot carries flag 8, the edge latch 0x83CC75C8 is clear and CommAPI vfn 0x48 is false: the 2-player desync rewind (f5 #4). The other sub_8330C890 call sites are stoppage, practice or tutorial states, FE re-entries to GAME_ON (0x8330C998) and AI0 sub-state 4 (0x8340A740). Flag 8 comes from the checker (sub_8313AFA8), so with sync records off it should not fire, but the barrier must cover it.
    - **Script activity.** sub_834D2348 (start), sub_834D2630 (stop) and sub_834C6388 stepping write the requested sub-state and read wall time. Stepping also spins on the render thread (sub_834C2B20).
22. **Shared RNGs (medium).**
    - Presentation code draws the main RNG (f1 #16), and the FE bridge can draw CRT rand on the sim thread. Neither state is captured, so suppressing both in re-sim keeps re-sim from adding draws. (corrected) One presentation draw sits inside a redone module: AI0 calls sub_834CE6A8 at 0x8340A990 every A tick. When GameModeFlags+0xF is set and +0x13 clear, its power-ring trigger sub_834CE470 draws the main RNG once at GAME_ON age 10 (0x834CE5F0-0x834CE604) and posts 'GameEvent::TriggerPowerRingEffect'. Skip that call in re-simulated ticks; its other branches run only in FACEOFF and GOOF_OFF.
    - Sim code's own main-RNG draws (ANT RandomizerFeature, a5 #27) would differ on a re-run. If they occur in live play, the 24-byte state at 0x83B3A88C must be captured with the sim.
23. (added) **The roster store is copied in and out every tick (high for the code; medium for where the buffers live).** Game vfn 0x20, sub_8289FF38, runs inside GameContainer::Tick on A and B ticks. Before the modules it copies both teams' GameTeam (type 6, 0x9678 B) and GameStats (type 7, 0x754 B) from the FE roster store at game+0x20 into `*0x83C1D610` and `*0x83C1D120` (0x8289FFC4, 0x8289FFE0). After them it writes them back (0x828A00A0, 0x828A00BC). Both run whenever the sub-state is not 0 or 3 (digest-3 T10). After a restore, the first re-simulated tick's copy-in reads the store as the last predicted tick left it. Unless the store's type-6/7 buffers (sources `*(gd+4+type×0x14+team×4)`) are captured and restored with the sim, they overwrite the restored GameTeam and GameStats, and stats from the mispredicted window survive. R9 must say whether those buffers sit in the arena.

## Hooks or design for the build

One thread-local flag, set by the rollback driver around re-simulated iterations, is tested by every "suppress" hook. (added) A thread-local flag sees only sim-thread work, so it relies on d11 patch 1 (jobs inline). A second flag, set while predicting, gates sync records. Re-sim iterations call only input staging, sub_828A0360 and GameContainer::Tick. With the B-tick modules, the FE bridge and the audio pumps suppressed, a re-simulated tick costs about the A-tick modules alone. That helps R3's c.

| Side effect | Handling | Function | Address | Purpose |
|---|---|---|---|---|
| Sim jobs (matrix, SOM, ITK, rwphysics, analysis, sample DB) | Redo | job kick (d11 patch 1) | sub_826FFA00 | Run them inline, so none outlives its tick. Without the patch, join sample-DB items (sub_835F3A88) and CollisionReport before capture and restore. |
| Allocations that outlive a tick | Redo (arena) | R9 hooks | sub_827136F8, sub_82714390 | As in R9. |
| Input staging | Redo | sub_8360E7D8 via sub_8360E988 | 0x8360E7D8 | Apply each re-simulated tick's record (feeder). |
| Outgoing flag word NhlLocal+0x1C0 | Redo with undo log | flag set / clear | 0x8360D630, 0x8360E4D8 | For callers in 0x8330-0x835F, log tick, slot, bit and old value. On restore, undo entries after the restore tick; re-sim rewrites them. FE writes stay. |
| Sync records and resynch | Suppress (prediction and re-sim) | sub_83210970 (thunk 0x83213AD0); sub_832107A0 | 0x83210970, 0x832107A0 | Return without counting or queuing. Keep the 2-player check off. |
| Netcode receive and 'osdk' flush | Suppress | sub_831489F8 | call 0x828AE170 | Not called in re-sim iterations. |
| Own input build and send | Suppress | sub_83145AA0 | call 0x828AE178 | One record per real tick; the feeder captures it. |
| Roster-store copies (GameTeam, GameStats) (added) | Redo, with the store captured | sub_8289FF38 | type-6/7 buffers of game+0x20 | Restore the buffers with the sim, or the first re-simulated copy-in overwrites the restore (finding 23). |
| Gameplay SFX (record or play gate) | Suppress | (corrected) sub_83372A60, the record entry under both gates sub_82DBCA50 and sub_82DD8500 | 0x83372A60 | Return while re-simulating. |
| Crowd event reactions (added) | Suppress | CrowdsEventHandler listener vfn 4 (ctor sub_82DCC1A8) | vtables 0x820C97A4-0x820C99C0 | Not recorded. Count audible repeats first (open question 2). |
| AI0 power-ring trigger (added) | Suppress | sub_834CE6A8 | call 0x8340A990 | One main-RNG draw and a TriggerPowerRingEffect post at GAME_ON age 10. |
| Replay SFX post | Suppress | sub_83370BD0 | 0x83371A38 | Skipped with the ReplayModule; drains at the next live B tick. |
| Crowd job and crowd audio | Suppress | crowd kick in sub_833A4430; join sub_834301A8 | 0x833A44A0, 0x8340A9AC | Skip both together. The analysis forks in sub_833A4430 still run. |
| Commentary | Suppress | SpeechService request methods | vtable 0x820B9004 | Listeners come from sub_834C39A0. The exact request entry is found at runtime. |
| Audio pumps | Suppress | sub_83430B08; 0x82D8DA38 | AudioModule vfn 4; call 0x828AE17C | Once per real tick. |
| Rumble | Suppress | sub_8360D670; 0x8360D6D8 | 0x8360D670 | Drop starts and stops. |
| Replay recorder, A half | Suppress | sub_8336EF00 | call 0x83402C44 | Includes the BipedSaveCmpJob kick (sub_8335D1A8). |
| Replay recorder, B half (frames, buckets, decode cache, highlight save) | Suppress, no rewind | Module::Update when `*this` = 0x821ED49C | sub_83438728 | Also skips the module's queued-message drain. |
| Replay hold counter | Suppress | INhlReplayModule vfn 0x20 | call 0x828AE164 | Counts real ticks. |
| B-tick presentation (controllers, ScriptsManager, bank streaming) | Suppress; barrier on script activity | Module::Update when `*this` = 0x820D73B4; sub_834D2348, sub_834D2630 | sub_83438728 | A script start or stop in a predicted tick ends prediction. |
| FE bridge | Suppress; barrier if a window record carries 0x1000 or 0x2000 in any slot, or the sub-state is 5 | sub_829978F8 | call 0x82FEC7BC | Avoids Flash events, menu flags, CRT rand draws and milestone patches. |
| Overlays | Suppress | sub_8351E798's OverlayManager calls | 0x8351E798 | The latch notify (sub_82E268C0) fires only on a sub-state change, which is a barrier anyway. |
| Achievements | Suppress | AchievementManager vfn 0x20 | sub_82957848 | Predicted awards can be false: accept that, or defer to confirmation. |
| Telemetry | Suppress | INhlTelemetry vfn 0x20 implementation | getter 0x8289F4B0 | Output to a server only. |
| Stoppage entry (whistle, goal and period events) | Barrier with rewind | whistle handler; (corrected) SITCOM_Resynch from UIN_CheckForResync | sub_83326280; call 0x83512970 | In a predicted or re-simulated tick: flag it, finish the tick with suppression on, restore to its start, and run it once its record is confirmed. |
| AdaptivePlay disk load | Barrier | sub_8357AD60 | 0x8357AD60 | Not expected in predicted play; assert. |
| Render signal | No change | post-pass call | 0x828AE1F4 | Already once per pass. Do not hook sub_8345AA48. |
| Pass pre and post work (P1-P10, post) | No change | sub_828ADFD8 | — | Runs once per pass. |

Changes to the plan's 2.8 table:
- Sync records are made inside AI0, so "not running netcode" does not cover them.
- SFX are recorded, so they are not silent by construction.
- The replay recorder should be suppressed, not rewound.
- The render-signal hook belongs at the call site.
- (added) The FE roster store must be captured with the sim (finding 23).
- (added) GAME_ON has a second exit, SITCOM_Resynch, that needs the same barrier as the whistle.

## Open questions for runtime experiments

1. With the re-sim flag on, does any import other than locks, TLS and the job API fire from the sim thread? (Tag import_trace with the flag.)
2. Online GAME_ON: is sub_8335D138 true on every tick? Do all audible gameplay sounds come through sub_82DBCDE0 or sub_82DE4390? (Count sub_82DBA220 and sub_82DD7838 calls by caller.) (added) Do repeated CrowdsEventHandler reactions make audible repeats? Does every audio listener hang off the AudioModule dispatcher (AudioModule+0xD8, attached at 0x8346658C)? If so, one hook there could replace the SFX, crowd and commentary rows.
3. Which SpeechService method issues commentary? Is commentary on in Versus, HUT, and modes 3 and 5?
4. Do the Presentation and Replay modules' queued dispatchers (Module+8) receive messages from A-tick code in live play? If so, drop or deliver what re-sim queued.
5. How often does a W-tick restore point fall before the open bucket? This only matters if a later build chooses rewind.
6. How often do sim-band flag writes fire in live play, and does the undo log ever revert a bit that was already sent?
7. In online play, which state is sub_82996CD8 in? Does GameMenuManager write flags every tick, and does sub_82977CA0 draw CRT rand?
8. (corrected) Does every exit from GAME_ON enter sub_83326280 or sub_8330C920? (Log SITCOM changes against both entries.) Does any FE path call game vfn 4 (interface state, finding 1) during live play?
9. Does the SDK's XAM layer persist achievement awards? Does the RinkSide Blaze server accept Osdk telemetry?
10. Does sim code draw the main RNG (ANT RandomizerFeature) during live play, and how often?

## Assumptions

- Static reading of a title-screen dump. Runtime pointers and flags, such as GameModeFlags and the commentary registration, are inferred.
- Re-sim runs whole tick bodies inside one pass, and prediction happens only in live play, as plan 2.8 says.
- Reachability follows direct calls and tail branches only. Virtual calls were resolved only where read here, so the scans are lower bounds.
- Service names come from registration and allocation strings.
- d11 patches 1 and 2 are adopted. The R9 arena captures objects created in CreateGame, including the module dispatchers.
- (corrected) The whistle handler is not the single exit from GAME_ON: SITCOM_Resynch from the 2-player rewind is a second (f5 #4). No third was found among the 28 sub_8330C890 call sites for online states; virtual paths were not followed.

## Verification

Adversarial re-check against the image with the helper and in-process scans (`<scratchpad>\re\work\resim-verify`: q.py, listeners2.py). F = finding.

| Claim | Verdict | Evidence |
|---|---|---|
| Tick-loop calls and order (F1) | CONFIRMED | 0x828AE128-0x828AE1D0 re-read; M vtable 0x821ED400 slot 0x20 = 0x8335D118, which decrements 0x83C31E98 |
| Counter 0x839ACC38 has no reader (F1) | CORRECTED | It also sets byte 0x83B6F618 (0x828AE1AC); the index has no reader of either |
| FE bridge at 0x82FEC7BC on A and B ticks (F1) | CONFIRMED | Gated only by REVEAL vfn 0x1C (0x82FEC7A8), ahead of the vfn 0x24 phase test |
| Skip counter 0 in live play (F1) | CONFIRMED (medium) | Resets on any frame without all-slot 0x200 (0x828A03FC); own 0x200 cleared at SYNCHING exit (0x8330D4A0) |
| Game vfn 0x18 side effects (F1) | ADDED | sub_828A00E0 acts only when +0x4C ≠ +0x48; Replay vfn 0x24 call at 0x828A01B4-0x828A01CC |
| No socket or time import from the modules (F2) | CONFIRMED | Independent closure (4,878 nodes) from module, game-vfn, bridge and staging roots: no network or clock import |
| Bank streaming chain (F3) | CONFIRMED | 0x834D5128 → 0x834C5D9C → 0x834C5CA0 → 0x834C20F0; skipped when byte 0x83CB5C9D is set or game+0x38 is 5 |
| Highlight save gated by +0x157F8 (F3) | CORRECTED | Call 0x83371980 is unconditional; work needs +0x157F0 (0x8337119C); +0x157F8 gates the lock (0x83371978) and poll (0x833714E0) |
| +0x919D's only writer is sub_83562650 (F3) | CORRECTED | Only setter (0x83562680, from 0x83141840); sub_8357AD60 clears it (0x8357ADD0) |
| AdaptivePlay call sites (F3) | CONFIRMED | r3 = `*(G+0x1AC)` at 0x83402D68; third caller sub_8357B0B0 is match load (← sub_833FA758 ← sub_8340B168 ← sub_828A9AF0) |
| Only thread start is the lazy FS thread (F3) | CONFIRMED | sub_82766F60 calls sub_82766E40 only when device+8 is clear (0x82766F9C) |
| ICE dev save path (F3) | ADDED | NtCreateFile via sub_8268F1B8 → sub_82693108 → sub_82693938 → sub_82699C90 |
| Job sites; kick does not wait (F4) | CONFIRMED | 0x833A44A0, 0x8340A9AC, 0x8336EF74; sub_8335D1A8 kicks on handle M+0x4480 with no join |
| Sends sit in the netcode calls (F5) | CONFIRMED | 0x83148A2C → 0x831423C0 → 0x83142360 → 0x83211484 ('SendBuf'); 0x83145AE4 is sub_8313A930's only caller |
| 21 gameplay-band flag sites; live list (F6) | CONFIRMED | 13 set and 8 clear callers in 0x8330-0x835F; listed sites re-read |
| FE writes the flag word outside ticks (F6) | CORRECTED | GameMenuManager path runs in the per-tick bridge: sub_829ECEF0 → sub_829AE160 → sub_829EECD8 → sub_829EC898 |
| Sync-record site, gate and target (F7) | CONFIRMED | 0x8337D7BC-0x8337D7FC; 0x8289F470 = `*0x83B6DCFC`; slot 0x8217D16C → thunk 0x83213AD0 → `*0x83C19FD8` |
| Every 10th in-play call queues a record (F7) | CONFIRMED | +0x3C0C mod 10 (0x83210998-0x832109A8); push 0x83210A24; counts only in play (0x83210A54) |
| Resynch clears both queues (F7) | CONFIRMED | vfn 0x18 at 0x8351291C; sub_832107A0 resets `*0x83C19FD8` and `*0x83C19FD4` |
| Gate 1, 58 sites, predicate (F8) | CONFIRMED | 0x82DBCA84-0x82DBCADC; 58 sites in 47 functions; sub_8335D138 re-read |
| Gate 2 and FIGHT (F8) | CONFIRMED | State test 0x82DD8530; sub_82DCD228 → sub_83372A60 (0x82DCD280) |
| Synchronous delivery (F8) | CONFIRMED | sub_82756448 calls subscribers under its +0x70 lock; dispatcher at AudioModule+0xD8 attached at 0x8346658C |
| One record entry for both families (F8) | ADDED | sub_83372A60's only callers are 0x82DBCAB4 and 0x82DCD280 |
| Stamp, 4,004-byte block, 5-id ring, post, listener (F9) | CONFIRMED | 0x83372AB4-0x83372AC4; 0xFA4 at 0x8336C120; 5 at 0x83370BAC; 0x83371A38; 0x820C2CB0 = sub_82DBCDE0 |
| Replayed SFX play only through SfxSystem (F9) | CORRECTED | CrowdsSystem listener sub_82DE4390 (0x820C8AD0) takes the same message and plays family 2 |
| Re-sim is not silent (F10) | CONFIRMED | Follows from F8-F9: dedup is by frame id only |
| Crowd job chain (F11) | CONFIRMED | 0x8343015C, 0x83355E94, 0x835E7160; 0x835E2640 calls getter 0x8289F6D0 = `*0x83B6DDB0` |
| Crowd sound comes only from the job (F11) | CORRECTED | 42 CrowdsEventHandler listeners react to Audio::Event::* inside the tick; script-tag one plays via sub_82DD7838 |
| Commentary gate; service names (F11) | CONFIRMED | +0x16 test 0x834C39CC, CommAPI vfn 0x34 at 0x834C39E4; sub_82D8DA70 name/store pairs 0x82D8DA84-0x82D8DD18 |
| Scripts call SfxService vfn 0x24 (F11) | CORRECTED | sub_834361F8: SfxService vfn 0x18 (0x83436268); vfn 0x24 is on Render::Transition |
| Pump covers music and notifications (F11) | CORRECTED | sub_82D8D440 also runs the SFX, crowd and speech updates |
| 11 sites call sub_83512FC0 (F12) | CORRECTED | Only caller is sub_834F6640 (0x834F66D4), which has 24 call sites in 17 functions |
| Rumble gates, chain and stops (F12) | CONFIRMED | Bits 8-15 test 0x8360D670; flag 0x20 at 0x8360D6A8; 0x8360C75C → 0x82896D1C; stops 0x8360D6E0, 0x8360FD50 |
| Recorder writes (F13) | CONFIRMED | 0x83402C44; 0x83367954, 0x83367960; join 0x82D63A10; 0x82D63A74; bucket close at 8 (0x82D63A7C) |
| Decode-cache invalidation (F14) | CONFIRMED | 0x82D61FF4 clears the old owner's +0xDC |
| Open-bucket rewind list (F15) | CORRECTED | Cursors 0x83BE3780/84/94, table 0x83BE37B8, H+0x2C/+0x30, H+0x6C counters and H+0x614 are also written |
| Playback reads M+0x43D8 under the lock (F15) | CONFIRMED | 0x83367A90/0x83367A94; skipped while byte 0x83C31DD2 is set |
| Event-history stamp reads H+0x40 (F16) | CONFIRMED | 0x833C5A50-0x833C5A68 |
| FE bridge contents (F17) | CONFIRMED; ADDED | vfn 4 = sub_829ECEF0 (0x8204DBA0); rand via sub_82A5CFB0; added whistle post 0x8330CF68 and SimFacade requests |
| Overlays and achievements (F18) | CONFIRMED | 0x8351E7C8-0x8351E9C0; 0x82E26940 only when +0x30 ≠ +0x2C; vtable 0x8202F17C slots 0x18/0x20; id 0x17 at 0x833C9420 |
| Telemetry registered by sub_8314AFF0 (F18) | CORRECTED | Stored at 0x8314D6E0 (sub_8314D628); sub_8314AFF0 stores 0 (0x8314B058) |
| Live handler identified by its vtables (F18) | CORRECTED | Same vtables in seven GoalAwarded and seven EndPeriod static listeners; Live callbacks call XMsg wrappers 0x83067388/0x83067448; sub_828A3B98 is reached through the thunk 0x828A3E60 in vtable slot 0x820146D4 (its caller not re-traced) |
| Logging is gated or rare (F19) | CONFIRMED | +0x10 test 0x82E28BA4; scans reach the debug print only through sub_82E53E80 (0x82E53ED0) and the job helper |
| Render signal (F20) | CONFIRMED | sub_8345AA48 runs inline when +4 is 0, else sets +0x11; its other callers are init (sub_828B0720) or render |
| Whistle handler is the only GAME_ON exit (F21) | CORRECTED | SITCOM_Resynch at 0x83512970, gated at 0x83512924-0x83512960 (latch, flag 8, CommAPI vfn 0x48) |
| Script start and stop write the sub-state (F21) | CONFIRMED | Writes in sub_834D2A00 (0x834D3148-0x834D318C) |
| Re-sim adds no main-RNG draws (F22) | CORRECTED | 0x8340A990 → sub_834CE470 → 0x83264378 at 0x834CE604 (GAME_ON, age 10) |
| Roster-store copies (F23) | ADDED | In at 0x8289FFC4/0x8289FFE0, out at 0x828A00A0/0x828A00BC |
| Commentary request entry; one audio-dispatcher hook | UNVERIFIABLE | Virtual dispatch; needs the runtime counts in open questions 2-3 |
