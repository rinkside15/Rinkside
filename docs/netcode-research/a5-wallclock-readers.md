# A5 prep: wall-clock readers on the sim path

Static reading of the dumped game image. All addresses are guest addresses. Each claim has a confidence: high, medium or low. "Synchronised" means the effect reaches other copies only through this copy's own input record (its local-slot flags or pad bytes), so every copy applies the same result.

## Question

Which reads of wall-clock time are reachable from the sim tick's A and B phases, and from the per-pass pre and post work in sub_828ADFD8? The sources traced are the guest timer 0x83BF9220 (getter 0x82E54D08), the EA stopwatch sub_8265CAD8 (mftb), QueryPerformanceCounter and every kernel time import. For each reader: what does the value feed, can it change sim state, and is that effect synchronised through the input stream? Which readers must be driven from the tick, so that a referee rebuilt from the tick log at CPU speed matches a real-time run? What is the single cheapest interception point?

## Answer

1. (corrected) Apart from blocking waits (findings 9, 14), gameplay and presentation code reads wall-clock time directly only through the guest timer 0x83BF9220, and every such read ends in sub_8265CAD8. The only other clock use there is the LCG seed helper 0x82657C78, which uses mftb only for seed -1. One indirect path exists: every B tick on which the scripts step pumps the FE, and the FE pump paces itself by its own QueryPerformanceCounter stopwatch 0x83BCE5B0 (finding 30). KeQueryPerformanceCounter is not imported.
2. (corrected) The timer's two stopwatches have different users. On the sim path the ns one (0x83BF9248) feeds the ScriptsManager timeline, the FE watchdog and its job stamp, two camera hold timers, srand(-1) and the P6 seed stamp (finding 22). It also feeds outputs only: the pass delta, the offline tick source, rumble and the audio frame index. Off the sim path, sub_83624D60 (render band), sub_836A4CE0 (a registered callback) and FE practice screens read it too. The ms one (0x83BF9230, vfn 4) feeds the net pump, input production, strategy-flag timeouts, FE waits and offline drills.
3. (corrected) One reader changes sim state on an observer outside the input stream: the ScriptsManager steps by wall time during ICE cinematics, and while the top script's vfn 0x28 is true. In the second case a gap of under one frame means no step at all. Script start and end set the requested sub-state (2 idles AI1's gameplay) and PRE_FACEOFF readiness.
4. (corrected) The FE watchdog, the FE pump inside the scripts' render handshake (finding 30) and the camera timers also follow wall time; their sim effect is unproven. Each ms reader is synchronised, transport-only, blocking-only or offline-only. So plan section 2.7 overstates sub_83482CC0 and the strategy-flag pair.
5. Drive the ns stopwatch from the tick. Keep the ms one on real time: frozen, it would stall the 16 ms receive pump whenever no tick is due and stop the FE pause and quit waits from timing out.
6. The cheapest single point is a hook on sub_8265CAD8. When r3 == 0x83BF9248, return base + loop ticks x 16,666,667 ns, with base latched at the match's first sim tick. Otherwise call the original. (corrected) Side effects: every other thread that reads 0x83BF9248 (the FEUpdate job worker, render- and audio-side readers) then sees virtual time too. A thread filter must still drive the job's stamp (call at 0x82E560CC), or the watchdog compares real time with virtual time. The FE watchdog then counts loop ticks, so it never fires in a pass with no ticks (finding 23). The hook does not cover the FE's own clocks. If those prove to matter, one more hook on sub_8278EA10 (r3 == 0x83BCE740 or 0x83BCE5B0) covers both.
7. Outside the tick but enough to fail A5 on its own: the main RNG 0x83B3A88C is seeded once at boot from KeQuerySystemTime (0x828B1650). Pin it from the tick-log header by hooking 0x82775F68. (corrected) Also confirm that gsmp reseeds the sim thread's CRT rand at match start. Without it, CRT rand can keep a clock seed (findings 22, 29).

## Findings

### Sources

1. **The guest timer.** 0x83BF9220 is a static object (vtable 0x820E1184), built by the static initializer sub_837BC618 -> sub_82E563A0.
   - It holds two EA stopwatches, each started once and never restarted: +0x10 counts ms (units 4) and +0x28 counts ns (units 2). The getter 0x82E54D08 only returns the object's address.
   - vfn 4 (sub_82E56018) reads ms. vfn 8 (sub_82E55FB0) is seconds: vfn 4 divided by +4.
   - ns readers call sub_8265CAD8 on +0x28 directly, or through the {start, stop, running} helper sub_82E56040.
   - A stopped stopwatch (+0 == 0) returns its accumulator without reading mftb (0x8265CAFC).
   - High.
2. **Coverage.** All 109 getter call sites were classified by what follows the call: ns stopwatch, vfn 4, or the +8 units field. No code reads the stopwatch fields itself, and no direct reference to 0x83BF9230 or 0x83BF9248 exists. High; the cross-reference scan is heuristic, but every sim-band site was read.
3. **Kernel time imports.**
   - Present: KeQuerySystemTime (thunk 0x8398D35C) and KeQueryPerformanceFrequency (0x8398D13C, a constant).
   - Not reads: NtCreateTimer, NtSetTimerEx and NtCancelTimer; the RtlTime* conversions; KeDelayExecutionThread.
   - The data import KeTimeStampBundle (slot 0x82000660) is read only by GetTickCount at 0x83069398.
   - KeQueryPerformanceCounter is not imported. QueryPerformanceCounter is the guest leaf 0x83067A20 (mftb).
   - Names are mapped by kernel ordinal. High.
4. **Nothing else in sim code.** None of the 93 mftb sites lies in 0x8320-0x836F. None of the call sites of QueryPerformanceCounter (33), GetTickCount (26), KeQuerySystemTime (7) or CRT time() (sub_83077068) lies in that range either.
   - Code there reaches a clock only through sub_8265CAD8 or the seed helper 0x82657C78.
   - Exception: render-side code in the range keeps its own clocks: the replay playback task sub_8361D068 (timer 0x83D208C0) and a frame profiler (sub_836700C0). It runs on the render thread.
   - High for the scan. Medium that no function pointer reaches these primitives from sim code.

### B phase

5. **ScriptsManager step.** (corrected) Each B tick, PresentationModule sub_82E51E38 runs sub_834D50D8 unless the requested sub-state (game+0x30) is 3. sub_834D50D8 returns at once if byte 0x83CB5C9D is set or game+0x38 == 5. It calls sub_834D2A00 only when an ICE service exists and no cinematic plays, and then always calls sub_834C6388. sub_834C6388:
   - takes the ns delta since its last call (+0x580, updated on every call, so a delta it does not use is lost), converts it to 60 Hz frames (x 6e-8, 0x82261A1C) and clamps it to 5 (0x83ADA8EC);
   - returns without stepping if the current sub-state (game+0x2C) is not 2 and no ICE cinematic is playing (ICEService *0x83B6DE00 vfn 0x18, then 0x8268EAD0);
   - if the top script's vfn 0x28 is true: steps by the wall delta when at least 1.0 frame (0x83ADA8E8) has passed. Below that it steps 2.0 if +0x589 is set, and otherwise returns without stepping. sub_834D50D8 clears +0x589 at its end (0x834D5198), so it is normally clear here, and back-to-back B ticks in one pass mostly do not step;
   - otherwise steps by the wall delta, however small, while ICE plays, and by a fixed 2.0 frames when it does not;
   - before stepping, runs the render handshake sub_834C2B20 (finding 30);
   - feeds the step through a 10-sample moving average (sub_834C2AC8, ring at +0xAC). The average advances the script controllers (+0x3DC list, vfn 4), +0xE4 and the ICE timeline (sub_8268F1B8, average/60 s).
   - High.
6. **Re-anchoring.** sub_834D2A00 re-reads the ns stopwatch into +0x580 right after a script's start call, vfn 0xC (0x834D2E18, 0x834D2E94, 0x834D2FFC). (corrected) The constructor sub_834D1F98 (match load: sub_828AD098 -> sub_834D22C0) zeroes +0x580, so the first step of a match is clamped to 5 frames. sub_834D2A00 also runs on A ticks, from AiModule0's sub-state 4 path (sub_8341CA80 -> sub_834D51B8) and from SITCOM SYNCHING exit (0x8330D4EC). So the A phase reads the ns stopwatch too. High.
7. **What the timeline changes.**
   - Script activity sets the requested sub-state: +0x30 = 2 when a script starts (0x834D3170-0x834D318C) and +0x30 = +0x38 when it ends (0x834D3148-0x834D3168).
   - The two writes need flag +0x57A (start) or +0x57B (end), apply only from sub-state 0/1 or 2 respectively, and are skipped while +0x30 is 3 (0x834D3128-0x834D3144).
   - In sub-state 2, AiModule1 runs only its TeamStrategy calls: no locomotion or animation, puck AI, UIN input or sim timer (digest-3 T14, corrected).
   - PRE_FACEOFF moves on only when the scripts are idle or a skip arrives (sub_834D52F8; digest-3 D12).
   - So wall time decides how long skaters and puck idle in a stoppage and when this copy is ready for SYNCHING. That is game sub-state, positions and AI.
   - Not synchronised on an observer. Player copies report readiness with flag 0x200 in their own records. The referee has no slot, so nothing aligns its own timeline before the barrier-exit record.
   - High for the mechanism. Medium for how much of it survives the next FACEOFF restore.
8. **Presentation also drains the main RNG.** (corrected) Counting direct calls of 0x82775F58 and its thin wrappers (0x83264378, sub_83264380, sub_832643D0 and others) gives about 250 draw sites: 20 in 0x834C-0x834D and 43 in the camera band 0x8343-0x8346. Sim-tick code draws too (script casting sub_833235C8, crowd-collision audio sub_835E8DA8, anim-band sub_835E2630). With wall-paced scripts, the number of draws before a faceoff differs from run to run. The known path to gameplay is finding 27. Medium.
9. **ReplayModule** (sub_83371880) reads time only inside EA::Jobs waits and file waits: QueryPerformanceCounter in the sub_826FE130 family, and GetTickCount deadlines in sub_82767490. No sim effect. Medium-high.

### A phase

10. **Strategy and line-change flags.** AiModule0 reaches sub_833DD4E0 through sub_833A91C0 -> sub_833A62E0 -> sub_83393970.
    - Raise: when setting +0x28 is non-zero, sub_833DD4E0 sets the team's local-slot flag (0x200000 or 0x400000) with 0x8360D630 and stamps the ms time at this+0x10C/+0x110 (0x833DD620). The setting is read from 0x83C740A0, or from 0x83C74824 when byte 0x83AC5F60+0x10 is set. (corrected) The raise also needs byte 0x83C780E9 != 0 (0x833DD5DC).
    - Clear: sub_833BAFE8 clears the local flag (0x8360E4D8) once now - stamp exceeds the setting, while any slot still shows it (0x8360DB20 over the merged flags at inputsys+0x14). Its other caller, sub_83527F70, behaves the same.
    - The value feeds only this copy's outgoing flag word, *0x83D18BEC+0x1C0+slot*8, and only when that slot is active (0x8360D64C).
    - Synchronised. A no-op on an observer.
    - The stamp itself is wall time written into the strategy singleton (*0x83C72948, returned by sub_833C38E8) even on an observer. Leave +0x10C/+0x110 out of A5 digests, or drive them.
    - High.
11. **Cameras** run inside the tick: AiModule0 calls NHLCameras vfn 0x30 and 0x64, and AiModule1's post-update calls vfn 0x34 (digest-3 T28). Two hold timers use the ns stopwatch:
    - CameraReplayInterface keeps its pick for 0.5 s of wall time (vfn 8, sub_83439180). It is created at boot by sub_834542F0 (constructor sub_83438C48). (corrected) Boot stores it at app+0x28 (0x828B0864). Camera code reads its replay interface from *0x83C927AC (written by 0x83434080 and the NHLCameras constructor sub_83462C68), probably the same object; not proven.
    - The camera class with vtable 0x8222F9EC clears +0xAC after 6 s (sub_83442118, 0x834423B8-0x834423E4). Its constructor sub_83441FE0 stamps +0xB0.
    - The sim reads camera state through NHLCameras vfn 0x280 (0x83462E58), which is true when +0x1A0 (special-camera mode) is set and +0x14 is non-null. When true, UIN skips human input (sub_8351C178).
    - (corrected) +0x1A0 is set by vfn 0xC4 (sub_834677A0), which SITCOM calls from FIGHT enter (0x8330D0C8), sub_833275C0 and FACEOFF update via sub_83433228, and initialised by sub_83454748. The camera update, vfn 0x28 (sub_83467E18), clears it when the requested camera (+0x1F0, set by vfn 0xD4 = 0x83434650) is 0x18-0x27 (0x83467FF8-0x83468018). The vfn 0xD4 callers were not traced. No static path from the timed fields to +0x1A0 was found, but none was ruled out.
    - Camera yaw reaches the sim only as pad byte 9 of the sender's record: synchronised.
    - Medium-low that these timers can never change sim state.
12. **Drills, practice and tutorial.** All of these readers use ms time:
    - sub_83482CC0 (AiModule1, only when 0x83AC5F60+0x15 is set, 0x83402DBC) adds stage times into +0x4C/+0x50 and then +0x34/+0x38, which are display times.
    - (corrected) sub_83481F10 (drill reset) and sub_8346E3D0 (FE resume) stamp +0x30 of the drill object *0x83C952C4. AiModule0's sub-state 4 path sub_8341CA80 calls sub_83481F10 only when that object exists (0x8341CAF8), not behind the +0x15 test. FE practice code creates it (sub_83486900) and match setup frees it (sub_834793E8).
    - sub_834795D0 debounces practice-mode commands. It is reached only past the same +0x15 test (0x83526DF8).
    - sub_83519948 is the update of Nhl::TutorialMode (object *0x83CC53FC). AiModule1 enters it only when +0x1A is set (0x83402D98).
    - The values feed drill scores and practice-mode switches, not online play.
    - High for the gates. Medium that online modes never set these flags.
13. **Animation manager init.** (corrected) sub_83357A10 is not on the tick: it runs at match load from the load task sub_828A0C18 (via sub_83357D28). It reads the ns stopwatch twice around asset setup (0x83357B38, 0x83357B50) and discards both results. No effect. High.
14. **Waits.** AiModule0 and AiModule1 also reach:
    - EA::Jobs WaitOn (sub_826FD840). It reads QueryPerformanceCounter at start and end for profiling and the timeout; the sim joins pass -1.
    - File waits on GetTickCount (AiModule0 -> sub_8341CA80 -> sub_8357AD60 -> ... -> sub_82766E40).
    - Both only block. Medium-high.
15. **Rumble, physics and audio.**
    - Rumble: AiModule0 -> sub_8360D670 -> sub_8360C698 sets a vibration end time (ns + ms x 1e6), and sub_8360C768 stops it each pass. Output only.
    - PhysicsModule (sub_833708D8, sub_8336AB28, sub_83370948) and AudioModule (sub_83430B08) reach no clock by direct calls.
    - High.

### Per-tick work outside the modules

16. **Audio update.** Each tick, 0x82D8DA38 runs the audio update sub_82D8D440. Its sub_82DB86E0 uses a wall-clock 60 Hz frame index (sub_82DC63C0: ns / 16,666,666). Audio only. High.
17. **Input production clock.** sub_83145AA0 runs it (sub_8313A5C8, ms, with the 66 ms fallback sub_83211348). The clock decides when this copy samples and sends a record. The record's content reaches every copy through the relay: synchronised. (corrected) On an observer it must be suppressed; that is a planned patch (digest-1b spectator route), not native behaviour. High for the clock.
18. **Other per-tick functions** reach no clock by direct calls: sub_828A0360 (skip check: a tick counter, not time), sub_82FEC758, sub_8289FF38, sub_828A00E0 and sub_8360E988. High.

### Pre-pass and post-pass work

19. **P1, pass delta.** The pass stores the ns reading at timer+0x40 and the delta since the last pass at +0x48 (0x828AE000-0x828AE024). Nothing reads +0x48. (corrected) Only the timer reset sub_82E54D28, called at boot (0x828B14E0), touches +0x40. Its other callers, render scene sub_83618890 and profiler sub_836726F0, reset other instances of the class (0x83D208C0, a heap object). No effect. Medium-high; the cross-reference scan is heuristic.
20. **P4, offline tick generator.**
    - sub_8360C2A0 divides the ns time by the period at tickSource+0x78. It stores the due 60 Hz periods at +0x80 and a render fraction at +0x88. sub_8360FCD8 then pushes that many local pad snapshots.
    - Online, sub_8360E098 installs the online queue at inputsys+0x10, and sim frames come from records only (digest-1a midjoin-09).
    - Medium that it has no online effect.
21. **P5, net pump.**
    - sub_8314E1A0 runs its receive and route work at most once per 16 ms of ms time (0x8314E1DC-0x8314E214).
    - Below it: a 2.5 s merge stall timer (sub_8313EA38, 0x8313ECD8-0x8313ECF4); session and bandwidth timers (sub_8320F200, the sub_8320FAD0 family, sub_83215068, sub_832169B8); DirtySDK mftb (sub_8311D1D8); and CRT date code on KeQuerySystemTime.
    - These decide when records arrive, and so how many ticks a pass runs, not what a tick contains. The 2.5 s stall action sends a Blaze request (sub_8314E0D8); no sim write was found.
    - Medium-high.
22. **P6, sub_82FD9A60.**
    - Online seeding is once-guarded (+4). It calls srand on the gsmp seed through sub_82982350 -> sub_82976B78; a seed of -1 is skipped (0x82982384).
    - sub_829821B8 stamps the ns low word at +0x47D4. (corrected) Its reader runs inside P6 itself: sub_82FD9A60 -> sub_82F71E40 (0x82FD9CA0) -> sub_82997BF0 -> sub_829892C0 passes the stamp to 0x82A5D020. In seed mode 1 that returns the stamp, and sub_829892C0 calls srand with it (0x82989464).
    - This runs only while +0x47D2 is clear. gsmp seeding (sub_82982350) sets +0x47D2 first, so the clock seed is skipped when gsmp is present. With a gsmp seed of -1 no srand happens at all, and CRT rand keeps whatever the FE last seeded (finding 29). Medium-low.
    - The per-pass HUT and online timers (sub_82F777F0, sub_82F7D4B8, sub_83121570, and time() via sub_82FE9808) belong to services.
    - Medium.
23. **P8, FE watchdog** (sub_82E56D98, called at 0x828AE0CC).
    - With job mode on (byte 0x83BF91A4), the FE update sub_8299B4A8 runs inline in the pre-pass only if more than 33 ms of ns time (0x820E12F8, scale 1e-6) has passed since the last FE run stamped 0x83A57068. (corrected) The FEUpdate job sub_82E560A0 (on a job worker), the inline path (0x82E56E08) and a static initializer (sub_837BC5E0) all take that stamp. After an inline run the watchdog clears job mode.
    - With job mode off, the FE runs inline every pass.
    - At real time the gap between the job stamp and the next pre-pass is close to 33 ms, so small timing jitter decides.
    - It feeds FE state, and the FE writes game+0x28/+0x30/+0x38 (digest-3 FE writers).
    - (corrected) Under the drive-mode hook the elapsed time counts loop ticks. The watchdog then fires only when two or more ticks separate the last FE run from the pre-pass, and never in a pass with no ticks. Inline runs then follow pass batching (open question 6), and in job mode the FE stops while records stall (open question 9).
    - Not synchronised. Medium.
24. **The FE's own clocks** bypass the guest timer:
    - the Apt frame delta, from a QueryPerformanceCounter stopwatch at 0x83BCE740 (sub_8278EA10 and sub_8278E5F8, called at 0x8299B4E8, 0x8299B514 and 0x8299B624);
    - a delayed-action queue with mftb deadlines (sub_82C472A8, 0x82C472EC);
    - (corrected) the FE pump sub_82996650, paced by the microsecond QPC stopwatch 0x83BCE5B0. Each time 33,333 us have passed (0x829967B0), it runs *0x83D945B4 vfn 8 (probably the ION script runtime) N times, between the current game's vfn 0x28 and 0x2C. The FE update calls it (0x8299B52C), and so do the pause and quit loops and the scripts' render handshake (finding 30).
    - The pause and quit flows, sub_829F10D8 and sub_829F1918, spin in Sleep(15) loops on the sim thread. They poll ms time for up to 15 s (0x829F1210) and 30 s (0x829F1AA8) while the session settles. Both exits continue the same way, so these loops only block.
    - Medium.
25. **Post-pass work.** sub_82FECA08, 0x8345AA48 and sub_828AA4C0 reach no clock. The idle Sleep(1) at 0x828AE210 is not a read. High for direct calls.

### Seeds

26. **Main RNG boot seed.** This is not on the tick path, but it decides A5.
    - App init sub_828B0720 calls KeQuerySystemTime through 0x83067050 (at 0x828B1650). It seeds the main RNG 0x83B3A88C with the low 32 bits of the system time (0x828B1654, seed function 0x82775F68).
    - This is the only seeding. The only code that touches 0x83B3A88C is the draw/seed pair 0x82775F58/0x82775F68.
    - Two referee processes therefore start with different main-RNG states.
    - High.
27. **Main-RNG consumers that can reach the sim.**
    - The milestone-restore reseed of AD+0xAC (sub_8341C8C8 at 0x8341C9A4; digest-3 S9, corrected).
    - ANT instance creation, which seeds each child node's LCG from a main-RNG draw (sub_832302C8 -> sub_8322CCC0).
    - Medium. Whether these paths are live online is for D10 and F2.
28. **The LCG seed helper 0x82657C78** maps seed -1 to mftb and seed 0 to 0xAAAAAAAA.
    - Sim callers pass the AD seed (sub_8332C358, and sub_83357A10 through sub_8321ABC8), or a seed copied from data or drawn from the main RNG (ANT code at 0x8322xxxx).
    - No writer of -1 to the AD seed was found; gsmp seeding skips it.
    - The only callers that pass a literal -1 are an online code generator (sub_82ECACD0) and the audio MusicBox (sub_835FCA28).
    - Medium.
29. **srand from the clock.** sub_82976B78(-1) seeds CRT rand, which is per thread, from the ns low word.
    - Its -1 callers are FE create-player, league, draft and pre-menu code. None was found on the in-match path.
    - (corrected) The FE runs on the sim thread, so a match that gsmp does not reseed keeps an FE clock seed. The seed-mode path in finding 22 also calls sub_82976B78 with a clock value that is not -1.
    - CRT rand's one gameplay caller is the SITCOM pick at 0x83325FE8 (digest-3). (corrected) Its function sub_833256A8 is reached only from the ScriptsManager's script start sub_834D2348, so its draws follow the script timeline.
    - Medium-low; FE reachability is hard to bound statically.

### Added by verification

30. **The scripts' render handshake pumps the FE.** sub_834C6388 calls sub_834C2B20 before every step (0x834C649C); script stop (sub_834D2630) and six camera-band functions call it too.
    - It sets +0x589 and the request byte 0x83CB363C, then loops up to about 500 times: FeApi (*0x83B6DCC0) vfn 0x40, then Sleep(1), until the render thread's replay playback task clears the byte (sub_8361D068 at 0x8361D2C0, or 0x8362F6E8) (0x834C2B44-0x834C2B90).
    - FeApi vfn 0x40 is sub_82996650(1), the FE pump of finding 24. It does real work only when 33,333 us of its own QPC stopwatch have passed. So FE script runs land inside B ticks at points set by wall time, and the ns hook does not change that. Their sim effect is as unproven as the FE watchdog's.
    - Speed: each stepped B tick waits at least one Sleep(1) plus render latency. If nothing on the render side answers, it waits about 500 Sleep(1) calls. This bounds a CPU-speed rebuild during stoppages.
    - High for the mechanism; medium-low for any sim effect.

## Hooks for the probe build

| Function | Address | Purpose |
|---|---|---|
| EA Stopwatch elapsed | sub_8265CAD8 | The interception point. Only when r3 == 0x83BF9248 (ns). Observe mode: log value, caller LR, thread and tick. Drive mode: return base + loop ticks x 16,666,667 ns, with base latched at the match's first sim tick. Leave 0x83BF9230 (ms) and every other stopwatch on the original. |
| Tick loop top | 0x828AE128 in sub_828ADFD8 | Tick counter for the virtual clock. Also log due ticks per pass (tickSource+0xC, read at 0x828AE118) to compare batching. |
| Scripts step | sub_834C6388 | Per B tick: log the raw delta, the branch taken (gated, ICE wall time, script wall time, fixed 2.0 or skipped), the averaged step (f1 after 0x834C64A8) and game+0x2C. |
| Script sub-state requests | 0x834D3168, 0x834D318C in sub_834D2A00 | Log the tick of each +0x30 write. An A5 diff should start here if anywhere. |
| PRE_FACEOFF readiness | sub_834D52F8 | Log the first tick it returns true in each stoppage. |
| FE watchdog | sub_82E56D98 | Log inline runs (path 0x82E56DF0), the job-mode byte 0x83BF91A4 and the elapsed value. |
| FE clocks | sub_8278EA10 with r3 == 0x83BCE740 or 0x83BCE5B0 | (corrected) Log the Apt delta and the FE pump's elapsed time. This becomes a second drive point if FE writes prove time-driven. |
| Scripts render handshake | sub_834C2B20; sub_82996650 past its gate at 0x829967B0 | Log loop iterations per call with the tick, and FE pump runs inside B ticks (finding 30). |
| FE delayed actions | sub_82C472A8 | Log expirations per pass. |
| Game-flow writers | Stores to game+0x28/+0x30/+0x38 (the FE writers in digest-3, sub_82996CD8, sub_834D2A00) | Log the writer's LR and the tick of every write. |
| UIN camera gate | 0x83462E58 (NHLCameras vfn 0x280) | Log its value per A tick (A8). |
| Camera hold timers | sub_83439180, sub_83442118 | Log the return value and +0xAC changes per tick. |
| Main RNG seed | 0x82775F68 (called at 0x828B1658) | Log the seed. Drive mode: seed from the tick-log header. |
| Main RNG draws | 0x82775F58 | Count draws per tick by caller band. |
| LCG seed -1 | 0x82657C78 | Log calls with r4 == -1. None are expected in a match. |
| srand from clock | sub_82976B78 | (corrected) Log every call with r3, caller LR, thread and tick, not only r3 == -1. A call from 0x82989464 is the clock seed mode of finding 22. |
| Local flag writes | 0x8360D630, 0x8360E4D8 | Confirm they stay no-ops on the observer. |

## Open questions for runtime experiments

1. Does ICE play during online stoppages (goals, period breaks, intros)? Count B ticks per cinematic in a real-time run and in a CPU-speed rebuild, first in observe mode, then in drive mode.
2. Does the script-driven sub-state 2 window change anything that survives the next FACEOFF restore (F3)? If not, the ns clock matters only for stoppage-time digests.
3. Are any FE writes to game+0x28/+0x30/+0x38 triggered by time (the Apt clock or delayed actions) in online modes? Compare the writer logs of two runs of one tick log.
4. Does NHLCameras vfn 0x280 ever differ between runs on ticks where pads apply (A8)?
5. Is the milestone-restore reseed from the main RNG live online (D10)? Do ANT random nodes affect biped proxies? Either one makes presentation's draw count, and the boot seed, part of sim state.
6. With job mode off, the FE runs once per pass. Does the number of FE runs per tick, which follows batching rather than time, change any digest between CPU speed and real time?
7. The base is latched at the first sim tick. Do stamps taken before that point (FE job stamp 0x83A57068, camera +0xB0, CameraReplayInterface +0x10) leak one run-dependent sample?
8. In the SDK, how are KeTimeStampBundle and GetTickCount updated? Confirm that nothing on the sim thread uses them beyond file-wait deadlines.
9. Under the drive-mode hook with FEUpdate job mode on, the FE does not run in a pass with no ticks, so it stops while records stall. Does anything the referee needs, such as session or flow handling, wait on the FE?
10. Which seed mode does 0x82A5D020 return in each online mode, and does every online mode carry a gsmp seed other than -1 (finding 22)?
11. How many handshake loops does a stepped B tick take on the null-GPU referee, and how much does that cap rebuild speed (finding 30)?

## Assumptions

- The referee is a full copy, as in plan section 2.7: a null GPU, with the FE and presentation running. It is an observer with no active slot.
- Online modes leave the practice and tutorial flags 0x83AC5F60+0x15 and +0x1A clear.
- Kernel import names were mapped from ordinals using the ordinal-to-name table in the NHL 12 reference. That table's addresses do not apply to this image.
- Digest-3 claims cited by ID (T14, T28, D12, S9) were not re-verified, except where this note gives an address.
- Virtual calls were resolved only where a vtable or call site is cited. The direct-call closure from the pass and module roots does not cover them, so a virtual path to a guest-timer reader could exist. The full list of guest-timer readers (finding 2) bounds what such a path could reach.
- One sim-loop iteration is 1/60 s. Under drive mode a B tick then advances the scripts by exactly 2.0 frames, the same as their fixed-step branch. (Verifier: true when B ticks are two loop ticks apart. A script started in the same update sees a delta of 0, so if its vfn 0x28 is true it does not step on that tick.)
- The referee keeps the NHL Render Thread and its replay playback task running, so the scripts' handshake (finding 30) is answered.

## Verification

Adversarial re-check against the image with the helper (static only). Numbers A1-A7 are the Answer items; 1-30 are findings.

| Claim | Verdict | Evidence |
|---|---|---|
| A1 | CORRECTED | Direct reads hold; blocking waits and the FE pump in sub_834C2B20 (QPC stopwatch 0x83BCE5B0) were missing. |
| A2 | CORRECTED | Getter scan (109 sites: 24 ns, 79 vfn 4, 4 at +8, 2 discarded) shows ns users the answer omitted. |
| A3 | CORRECTED | 0x834C641C-0x834C6494: the vfn 0x28 branch also takes wall time, and skips the step below 1.0 frame. |
| A4 | CORRECTED | Adds the FE pump (finding 30); ms-reader classes re-checked. |
| A5 | CONFIRMED | Net pump gate 0x8314E208-0x8314E214 (16 ms) and pause wait 0x829F1210 (15,000 ms) use the ms stopwatch. |
| A6 | CORRECTED | Hook point right; thread side effects, watchdog-under-drive and FE clocks added. |
| A7 | CORRECTED | 0x828B1650 -> 0x828B1654 -> 0x82775F68 (sole caller) confirmed; CRT rand caveat added. |
| 1 | CONFIRMED | sub_82E563A0 builds stopwatches (units 4, 2) at +0x10/+0x28; image holds +4 = +8 = 1000; 0x8265CAFC skips mftb. |
| 2 | CONFIRMED | 109 getter sites re-classified; no xref to 0x83BF9230/0x83BF9248; direct base refs only in the cited helpers and static init sub_837BC5E0. |
| 3 | CONFIRMED | Thunk 0x8398D35C import word 0x01010084 (ordinal 132); 0x83069398 reads *(0x82000660)+0x10. Ordinal names not re-derived. |
| 4 | CONFIRMED | Time-base scan: 93 sites, none in 0x8320-0x836F; QPC (33) and GetTickCount (26) callers none in the band. |
| 5 | CORRECTED | Stepping rule and gates re-read in sub_834C6388 and sub_834D50D8. |
| 6 | CORRECTED | sub_834D1F98 is the constructor (0x834D22FC); sub_834D2A00 also runs from AI0 sub-state 4 and SYNCHING exit. |
| 7 | CONFIRMED | 0x834D3128-0x834D318C; gating detail added. SITCOM SYNCHING enter sets 0x200 (0x8330D018). |
| 8 | CORRECTED | Cross-reference pointed at finding 25; site count depends on wrappers (about 250). |
| 9 | CONFIRMED | Direct-call closure of sub_83371880 reaches only EA::Jobs QPC and file-wait GetTickCount. |
| 10 | CONFIRMED | sub_833DD4E0, sub_833BAFE8, 0x8360D630, 0x8360E4D8, 0x8360DB20 re-read; extra gate and stamp caveat added. |
| 11 | UNVERIFIABLE | Timers confirmed (0.5 s at +8; 6.0 at 0x820A79E8); "never reaches +0x1A0" rests on untraced vfn 0xD4 callers. |
| 12 | CORRECTED | AI1 gates 0x83402D98/0x83402DBC and 0x83526DF8 confirmed; the AI0 drill call is gated by *0x83C952C4. |
| 13 | CORRECTED | sub_83357A10's only caller is sub_83357D28, from load task sub_828A0C18. |
| 14 | CONFIRMED | AI0/AI1 closures reach sub_826FD840 (QPC) and sub_82766E40 (GetTickCount) by the cited paths. |
| 15 | CONFIRMED | 0x8360C6E8 (ns + ms x 1,000,000), 0x8360C794; physics and audio closures reach no clock. |
| 16 | CONFIRMED | sub_82D8D440 -> sub_82DB86E0 -> sub_82DC63C0 (ns / 0xFE502A). |
| 17 | CORRECTED | Clock confirmed (0x8313A608-0x8313A62C); observer suppression is a planned patch. |
| 18 | CONFIRMED | Closures of sub_831489F8, sub_828A0360, sub_82FEC758, sub_8360E988 and FE bridge sub_829978F8 reach no clock. |
| 19 | CORRECTED | sub_83618890 resets the 0x83D208C0 instance, not 0x83BF9220. |
| 20 | CONFIRMED | sub_8360FD68 -> sub_8360C2A0 (ns / +0x78) -> sub_8360FCD8; the online-queue part rests on digest-1a. |
| 21 | CONFIRMED | 16 ms gate 0x8314E210; 2.5 s (0x9C4) at 0x8313ECF4. |
| 22 | CORRECTED | Guard +4 and -1 skip confirmed; the +0x47D4 reader runs inside P6 and can seed CRT rand from the clock. |
| 23 | CORRECTED | Logic confirmed at 0x82E56DB4-0x82E56E1C; inline runs stamp too; drive-mode behaviour added. |
| 24 | CORRECTED | Apt clock and mftb queue confirmed; the 0x83BCE5B0 pump clock added. |
| 25 | CONFIRMED | Closures of sub_82FECA08, 0x8345AA48, sub_828AA4C0 reach no clock; Sleep(1) at 0x828AE210. |
| 26 | CONFIRMED | Only 0x82775F5C/0x82775F70/0x82775F88 form 0x83B3A88C; 0x82775F68 has one caller. |
| 27 | CONFIRMED | Draws at 0x8341C9A4 and 0x8322CD08 (seeding at 0x8322CD18); liveness online stays with D10/F2. |
| 28 | CONFIRMED | 0x82657C78 logic; literal -1 only at 0x82ECACDC and 0x835FCC44. |
| 29 | CORRECTED | FE seed carry-over and the clock seed from finding 22 added; CRT pick runs at script start. |
| 30 | CONFIRMED | Added by the verifier: 0x834C2B44-0x834C2B90, FeApi vfn 0x40 = 0x82997358 -> sub_82996650(1). |

No claim was removed.
