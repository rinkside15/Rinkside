# F1, F2, D10: milestone timing and the faceoff reseed

Static reverse engineering of the dumped NHL Legacy (Xbox 360) image. Addresses are guest addresses; `sub_X` is a guest function. Nothing was run. Each claim carries a confidence (high / medium / low). "Record" means one merged 0xFC input record (2 sim frames online: an A tick then a B tick). `mgr` = MilestoneManager = `*(*(0x83C1E89C)+0x174)`. `AD` = 0x83C87508 (tick +0xA8, gameplay LCG seed +0xAC).

## Question

When does the MilestoneManager take and restore a milestone, relative to SYNCHING entry and exit and to the barrier-exit record? Can the stored milestone be patched after SYNCHING entry? What are its used length and section list? Who seeds the main RNG (0x83B3A88C, 24 B), and who draws from it during play? Do online copies hold the same main-RNG state at a faceoff restore? What does byte 0x83AC5F70 gate, and does anything write it? What other per-copy state does the restore pull in? Is D10 (the faceoff reseed) a likely cause of the drift seen 2-15 s into play, and what must C1 carry?

## Answer

1. Take: TakeMilestone sub_83410CC0 runs in AI0's milestone driver sub_8337D6E0, on the first simulated A tick after a request and before that tick's SITCOM update. Most whistles request it at the end of GOOF_OFF, so the take normally lands in STORYTELLER, before SYNCHING entry. It is at most one A tick after SYNCHING entry, always no later than the restore, and normally before the barrier exit.
2. Restore: the barrier-exit record X runs SYNCHING exit and FACEOFF enter on its A tick. sub_83426430, then sub_8341C8C8, run on the next simulated A tick: X+1, or one record later when team-mode frame skipping drops X+1.
3. (corrected) The stored milestone can be patched in place after SYNCHING entry, and this is by design: the GameTeamGlobal patches in the command executor sub_833DD4E0 and in sub_833CDA68 run only in stoppage SITCOM states, SYNCHING included (sub_8330CB90). Patches use two primitives, block re-serialization sub_82E28AC0 and single-field rewrite sub_82E289F0, so a probe must hook both. Used length is about 19.8 KB of the 22,000-byte buffer, in about 56 top-level sections; 40 of them are players.
4. The main RNG is seeded once, at boot, from a time word. Nothing reseeds it per match or from 'gsmp'. 242 call sites draw from it: presentation, crowd, replay, audio, FE, HUT, render-thread and load-time code. Online copies hold different states at every restore.
5. (corrected) 0x83AC5F70 is GameModeFlags+0x10, the game's online flag. sub_833EB8D0 rewrites it at the start of every A tick from NHLCommAPIInterface vfn 0x24; the only other writer zeroes it at match unload. It should be 1 online, so an online restore keeps the milestone's own gameplay seed and never touches the main RNG. Only one site sets its source to 1 (FE game mode 0x10), so every online mode must pass through that mode; a runtime check is still needed.
6. D10 is not a likely cause of online drift. HUT online has a separate first-faceoff seed-ordering hazard (claim 23). C1 needs no main-RNG state. It must carry the used bytes and mgr+0xC, and it must reset mgr+0x10. Every copy, a referee included, must run with the online flag set at its source; poking the byte does not stick.

## Findings

### Manager and timing

1. **Manager layout.** mgr+0 holds InitialMilestone, mgr+4 LastMilestone and mgr+8 FatalResynchMilestone. mgr+0xC is the NHLSimTimer tick at take, mgr+0x10 the restores since the take, and +0x14/+0x15/+0x16 the flags initial-taken, have-last and have-previous (constructor sub_8341C680). Each archive is a 0x34-byte SerialArchive (sub_82E29190): +4 buffer (0x55F0), +8 cursor, +0xC capacity, +0x14 slot (0 for all three), +0x18 mode (0 write, 1 read). The third archive is created only if 0x83AC5F70 != 0 at construction (0x8341C7E4). The manager is built in load step 16 (sub_828A48A8 at 0x828AD240, then sub_834263B8). GameModeFlags are built earlier, in load step 1 (0x828AD110). So online the third archive exists. High.
2. **Take requests.** All requests set byte 0x83C60F00 through 0x83379E28. The request sites are:
   - the whistle handler's direct PRE_FACEOFF path (0x833265FC; whistle reasons 0x14/0x15 in normal games);
   - a period transition (0x83326740, which also clears mgr+0x14, so InitialMilestone is retaken);
   - the end of GOOF_OFF before STORYTELLER (0x8332714C, only if period phase SitcomData+0x34 != 0);
   - POSTFIGHT enter (0x8332692C);
   - the game-start/period reset sub_83326018 (0x833261D4);
   - the tutorial (0x8332741C).

   (corrected) Other whistles go to GOOF_OFF (0x833265DC) with no take request, except fights (reason 0x13 → PREFIGHT, 0x83326814). Game over (period phase 0, 0x83326748) also ends in GOOF_OFF through 0x833265DC; its GOOF_OFF end requests no take because +0x34 is 0. The direct PRE_FACEOFF path needs reason 0x14/0x15 while GameModeFlags+0x16 is 0, or reason 0 while it is set. High.
3. **Take execution.** AI0 update sub_8340A670 calls the driver sub_8337D6E0 in sub-states 0, 1 and 2 (0x8340A9B4, 0x8340A8B0, 0x8340A7D0). Each call comes before the SITCOM update (0x8340A9BC, 0x8340A978, 0x8340A7D8). The driver takes first (0x8337D724), then restores if byte 0x83C60F01 == 1 (0x8337D750). In sub-state 3 neither the driver nor SITCOM runs. High.
4. **Take vs SYNCHING.** Online, the end of GOOF_OFF does not wait for presentation scripts. When CommAPI vfn 0x24 is true, the branch at 0x83326E44 skips the script-ready test at 0x83326E48-0x83326E70. The end depends on time-in-state against the duration from sub_83315808, on sub_833D9578 (injury processing), or on the input-stream skip barrier, so in-step online copies should take on the same record. (corrected) STORYTELLER (sub_83328930) and PRE_FACEOFF (sub_8330D278) leave when sub_834D52F8 returns true. That happens when the scripts are idle, but also on a skip (sub_8330C9B0: SitcomData+0x16 from the GOOF_OFF skip barrier, the local slot's merged 0x10, or pad votes), when SitcomData+0x24 bit 0 is set, or when the requested sub-state is 3. PRE_FACEOFF also needs a ScriptsManager to exist (0x834C2570 non-null). sub_8330C890 runs the new state's enter and update in the same call (0x8330C8E0-0x8330C914), so GOOF_OFF → STORYTELLER → PRE_FACEOFF → SYNCHING can all happen inside the request tick when the scripts are idle. The take then lands one A tick after SYNCHING entry. Either way it precedes the barrier exit, which needs this copy's own 0x10 (set at 0x8330D2F0) to come back through the merged stream. Medium.
5. **Barrier exit (record X).** SYNCHING update sub_8330D2C8 sets its own 0x10 on every A tick. It exits when AllValidSlotsHave(0x10) (0x8360DAD8 on NHLInputSystem+0x14) on record X. It then clears its own 0x10 (0x8330D314) and calls SITCOM_Resynch sub_8330C920 (0x8330D324). Online that calls CommAPI vfn 0x78 (sub_83148E78, which calls into the sync-record code at 0x8320EC20/0x8320EC30). It then stops any running script (sub_834CCF50, inferred) and calls sub_8330C890(3), which runs, in the same call:
   - SYNCHING exit sub_8330D470: clears its own 0x200 (0x8330D4A0); online it also stops the script and runs one ScriptsManager update;
   - FACEOFF enter sub_8331E8A8: sets its own 0x80000|0x100000, increments the faceoff counters, sets the requested sub-state back to the resume value and requests the restore (0x83C60F01 = 1 at 0x8331E914);
   - FACEOFF update: skips its faceoff logic while the restore is pending (0x83315C9C).

   High.
6. **Restore placement.** The restore runs on the first simulated A tick after X, inside the driver (0x8337D750 → sub_83426430 → sub_8341C8C8), which then clears the request. In team modes the 0x200 frame skip (sub_828A0360) still applies to the records after X, because their merged flags still carry everyone's 0x200. It skips frames 5-6 of every 6 (0x828A03E0-0x828A03F8), so the restore can move to X+2. The skip counter resets on any record without all-0x200 (0x828A03FC), so all copies skip the same records. SynchFrameData then forces SITCOM state 3 with time-in-state 0 (0x8330CB70 at 0x83410E44). The same tick's FACEOFF update runs the faceoff setup sub_833DEAE0 (0x83315CB4). The camera pick sub_83433228 runs on the next A tick (time-in-state 1, 0x83315C98). High; skip interaction medium.
7. **Hold signal.** Between ticks, byte 0x83C60F01 == 1 means the next simulated A tick will restore. Records X and X+1 can fall in one pass (up to 10-11 ticks per pass), so a hold at a pass boundary needs the pass to end after X. A copy can consume X before holding, which is one record more lead than holding before X. Medium.
8. **Online takes alternate buffers.** When the third archive exists, every take after the first swaps mgr+4 and mgr+8 (0x83410CCC-0x83410CFC). LastMilestone therefore alternates between two archive objects. After 6 restores of one milestone, sub_83426430 swaps back to the previous milestone when 0x83AC5F70 is set and have-previous holds (0x83426464-0x8342649C). The swap happens after the function's entry. (corrected) The swap does not reset mgr+0x10, so every later restore of the same milestone swaps again: restores 7, 9, ... load the previous milestone and 8, 10, ... the last one, until a take resets mgr+0x10 (0x83410D78). High.

### In-place patches

9. **Mechanism.** (corrected) Patches use two primitives. sub_82E28AC0 re-serializes a whole block into `*(mgr+4)` at the offset recorded when that block was last serialized. sub_82E289F0 rewrites one field, found by its offset in the block's descriptor, inside that block's recorded range. The paths are:
   - GameTeamGlobal block: 0x8340C288 (→ 0x82C35908 → sub_82E28AC0), called from the strategy/line command executor sub_833DD4E0 (+0x51C), the CPU-coach helper sub_8338FE78 and sub_833CDA68 (UIN);
   - GameDynamicStats block: 0x8340C2C0 (→ 0x82C355C0), called from the injury path sub_833CB2A0 (+0x228);
   - sub_834110D8, gated by sub_8346F700 and called from sub_833761F8, sub_833DC6A8 and sub_833DC858: TeamStrategy fields +0x28/+0x29 of both teams through sub_8337BF48 → sub_82E289F0, then the AD+0xD8 block through 0x833FA728 → sub_82E28AC0;
   - TeamStrategy field +0xCC: 0x834111E0 → 0x8337B978 → sub_82E289F0, called from strategy code sub_83381D18 (from sub_83382018, sub_8338EAF8, sub_8339D408);
   - fields +0x168/+0x16C of all 40 players: sub_83411160 → sub_834EA128 → sub_82E289F0, from sub_8337BC50. The per-tick FE bridge (sub_829ECEF0 → sub_829AE160 → sub_829EECD8 → sub_829EC898) calls it behind a per-team input-stream barrier on flags 0x1000/0x2000;
   - 13 fields from +0x17C of all 40 players: sub_834111A0 → sub_834EA188 → sub_82E289F0, from the injury path (sub_833CB2A0+0x234);
   - per-object vfn 4 = 0x8335E840 (→ sub_82E28AC0), in vtables at 0x821ED154 and 0x8220C194.

   The GameTeamGlobal, GameDynamicStats, sub_834110D8 and 0x834111E0 wrappers return unless have-last (mgr+0x15) is set; the per-player paths and the per-object vfn do not test it. High.
10. **Patches can land after SYNCHING entry, and their timing is per copy.** (corrected) Landing after SYNCHING entry is intended. The GameTeamGlobal patch in sub_833DD4E0 (test at 0x833DD9E0) and in sub_833CDA68 (0x833CDB94) runs only when sub_8330CB90 is true: SITCOM states 0-2, 8-0xB and above 0xD (PRE_GAME, PRE_FACEOFF, SYNCHING, POSTFIGHT, DONE, STORYTELLER, NISVIEWER), not FACEOFF, GAME_ON, GOOF_OFF or the fight states. The other paths test no SITCOM state. Online, in-step copies leave GOOF_OFF on the same record and then stay in states where sub_8330CB90 is true until FACEOFF enter at X, so this gate is in step. The per-copy element is the CPU coach sub_83393970. It runs from AI0 → sub_833A91C0 → sub_833A62E0 (0x833A6640) on A ticks of sub-states 0-2, between the milestone driver and the SITCOM update. It fires only when AD+0xA8 − AD+0x34 exceeds a tunable (0x833A65C8-0x833A65F8; 0x82DC7488 returns AD+0xA8), AD+0xA8 is a multiple of a tunable period (0x833A6600-0x833A662C) and the team is CPU-run or TeamStrategy+0x100 is 0. AD+0xA8 advances only in sub-state 1 (sub_83408670 at 0x8340A8C0). The ScriptsManager requests sub-state 2 when its +0x57A flag is set and resumes on +0x57B (0x834D3148-0x834D318C); digest-3 ties that to wall-clock script timing, so how far AD+0xA8 advances during a stoppage depends on each copy's script timing. Human strategy and line commands (sub_835289E8 → sub_83527F70, from AI1 sub_83402C60 in sub-states 1 and 2) follow the input stream. So in-step copies can reach a restore with different LastMilestones. Medium.
11. **The restore can patch what it just loaded.** SynchFrameData's line setup calls the line-change executor sub_833DCAE8 (0x83410FF4). Its children sub_833DC6A8 and sub_833DC858 call sub_834110D8, which can write the strategy blocks back into `*(mgr+4)` during the restore. Hash the archive at sub_83426430 entry, not after the restore. Medium (code); low that it fires in practice.

### Length and sections

12. **Section list.** The serializer sub_83410B10 uses one order for take and restore. Sections open with BeginSection sub_82E292F0. The order is:
   - GameTeamGlobal ×2, GameDynamicStats ×2;
   - IntimidationData (G+0x1A0), GoalieBotheredData (G+0x1A4);
   - "AD", which nests ACTOR_GLOB at AD+0xD8;
   - SitcomData;
   - for each team: TeamStrategy, then ForecheckAnalysis (G+0x1C8/0x1CC);
   - every object in 0x83C1D318[46] with obj+0x28 ∈ {0,1} (the 40 players, through each class chain's vfn 0x1C);
   - tPuck, tReferee;
   - BehaviourModels (*(G+0x1AC), when its descriptor exists);
   - GameState (*0x83C1D21C vfn 8).

   BeginSection and EndSection log `<name this="0x%x">` through the service at 0x83B6DD78. A section-list hash must use the names only, because `this` is a per-copy heap address. High.
13. **Used length.** From the earlier rebuilt descriptor tables the used length is about 19.8 KB. Player-object sizes are approximate (about 96 B per skater, 92 B per goalie). There is no capacity check against 0x55F0. At runtime, read it after a take as `*(archive+8) − *(archive+4)`. Medium.

### Main RNG

14. **State and entry points.** The state is six u32 words at 0x83B3A88C, advanced by the add-with-carry generator 0x82775E30. The draw entry is 0x82775F58. 0x83264378 is a tail thunk to it; sub_83264380 returns rand % n; sub_832643D0 and sub_83266330 return values in a range. Only three instructions address the state: 0x82775F5C in the draw entry, and 0x82775F70/0x82775F88 in the seed function 0x82775F68. No data pointer refers to the draw entries. High.
15. **Seeding.** The state is seeded exactly once, by app init sub_828B0720 at 0x828B1658, with the low word of a 64-bit time value from import thunk 0x83067050. The port's netplay.cpp describes this as a system-time word. Nothing reseeds it per match. 'gsmp' (sub_82FD9A60 → sub_82982350) seeds AD+0xAC and CRT srand, not this state. netplay.cpp's ReseedGuestRngs reseeds it only in the emulator-level netplay mode, not on the native online path. High.
16. **Draws during play.** There are 242 direct call sites in 130 functions. By band:
   - FE/UI 0x8290-0x82BF: 109 sites (the FE update can run as an EA::Jobs job during play);
   - presentation, camera and replay-highlight 0x8343-0x8346: 43 (for example sub_83463DB0 and sub_83464940 via sub_8335A9F0);
   - HUT 0x82F: 29;
   - ScriptsManager/commentary 0x834C-0x834D: 20;
   - render thread: 16 (skate spray sub_8364C480, crowd props sub_83690D88/sub_83693EF8, coach sub_836857D0);
   - audio 0x82DC-0x82DE: 7;
   - crowd 0x835E: 6 (sub_835E23F8 "NHL10_Crowd", crowd collision audio sub_835E8DA8);
   - the gameplay band 0x8330-0x8335: 7, all presentation or setup: the scripted story player-pick sub_833235C8 (3 sites, reached through sub_833256A8 from scripts sub_834D2348), crowd glass cower sub_83335E30, the replay weighted pick sub_8335A9F0 and replay-buffer setup sub_8335C778;
   - the ANT "RandomizerFeature" sub_8322CCC0, which gives each child node a main-RNG value when an instance is bound (vtable 0x8217E3C0, vfn 3 = sub_832302C8);
   - the loading screen sub_8340B460, and the offline restore (0x8341C9A4).

   On the sim thread, AI0's sub_834CE6A8 (0x8340A990) draws in A ticks: power ring, GOOF_OFF and FACEOFF presentation. The FACEOFF camera pick draws at 0x8343327C. No gameplay consumer was found on direct-call paths. Vtable-dispatched callers were not traced. (added) The story pick stores its result in the static block 0x83C1D3D0 (+0x238 at 0x83325A70), which is outside the milestone and read through getter 0x83314BB8 by script and presentation code and by sub_83335950. Digest-3 names the same parent, sub_833256A8, as the one gameplay CRT-rand caller, so this branch belongs in the runtime census (open question 6). Medium.
17. **Online copies differ at every restore.** The boot seed differs per copy. Draw counts follow wall-clock presentation and render timing, and draws come from more than one thread. The state therefore differs between copies at any faceoff. High. Weak evidence that this does not reach gameplay: two copies on one PC, which have different boot seeds, showed 0 of 600 differing sync records (digest-1a).

### Byte 0x83AC5F70

18. **Writer and meaning.** (corrected) sub_833EB8D0 is the only writer of a live value: `stb r11, 0x10(r31)` at 0x833EBA58, with r31 = 0x83AC5F60 from 0x833EB928. It takes no argument; it fetches CommAPI through getter 0x8289F270. The GameModeFlags reset sub_833E1BA8 (thunk 0x833E54C8, called at 0x828AD65C by the match-unload step sub_828AD470, in the same step as the manager teardown sub_8341C620) zeroes +0x0-+0x18, so the byte is 0 between matches. The value is NHLCommAPIInterface (*0x83B6DC7C, vtable 0x821681F8) vfn 0x24 = 0x83145F78. That calls INHLOnlineState (*0x83C17050; vtable 0x82167388) vfn 0x18 = 0x8313A3D8, which returns byte +4 of the online-state object (created with +4 = 0 by sub_83142210). INHLOnlineState vfn 0x1C (0x83462FF8, a generic `stb r4, 4(r3)`) sets that byte:
   - 1 only in the FE game-mode switch sub_829AD180, mode 0x10 (0x829AD674; the jump table at 0x8203D7E0 sends only mode 0x10 there; "online mode" is inferred);
   - 0 at the start of every mode switch while *0x83B6DCFC is null (0x8299EC4C), at match exit when the byte is set (0x829A24B4 in sub_829A2258, which also clears input flags 0x200/0x8000), and in online teardown (0x831490F4).

   The FE switch reaches the object through *0x83B6DD60, which holds the same pointer as *0x83C17050 (both set and cleared together, sub_83142210/sub_83140948). sub_833EB8D0 runs in load step 1 (0x828AD110), at the start of every AI0 update (0x8340A6BC) and in the rematch reset (sub_8331E470). Digest-3's "no direct writer" missed this base+offset store. The 'EnablePerfectAim' entry at 0x83AC5F50 is the neighbouring record and is unrelated. High.
19. **What it gates.** It gates:
   - the restore reseed (0x8341C974);
   - creation of the third archive (0x8341C7E4) and the fallback swap (0x83426478);
   - a service call in the driver (0x8337D7BC);
   - the online/offline line-change timeout thresholds (0x833DD5E8, 0x833BB05C);
   - (corrected) about 27 more reads (33 reads of +0x10 in all, from a linear base+offset scan), including animation (sub_8332CCB0, sub_83333F30, sub_83457C30), puck rules (sub_83504810), UIN and rewind (sub_835128C0, sub_83514A18, sub_83515BB0, sub_8351F008), AI (sub_83408820) and line-change code (0x833B-0x833C).

   Copies that disagree on it run different gameplay code everywhere, not only at faceoffs. High that it is the online switch; medium on each reader's effect.
20. **The online restore keeps the seed.** sub_8341C8C8 replaces AD+0xAC with a main-RNG draw (0x8341C9A4-0x8341C9A8) only when 0x83AC5F70 == 0. Online, AD+0xAC stays as deserialized from the milestone. Digest-1a C4 is right. Digest-3's "every restore reseeds" holds only offline. Digest-1b's "the FatalResynch fallback appears disabled" is wrong for online play. High.

### Other per-copy state the restore pulls in

21. **sub_8341C8C8.** It:
   - calls IFeApi (*0x83B6DCC0) vfn 0x34 when GameModeFlags+5 == 0 (0x8341C904);
   - writes the NHLSimTimer tick from mgr+0xC (0x8341C920);
   - calls the whistle handler with −1 if the restored AD+0xC9 == 0 (0x8341C954);
   - calls puck vfn 0x24 and zeroes the four words at 0x83CC41F4 (0x8341C984), as FACEOFF enter also does;
   - takes special paths for AD+0x1B0 == 0xEE or 0xFF and for a clock at 0:00 (0x8341C9AC-0x8341CA6C), where the game-start reset sub_833274E0 requests a new take.

   After the restore, sub_83426430 calls CommAPI vfn 0x68 with the archive; that slot is a bare `blr` in this build (0x82168260). High.
22. **SynchFrameData sub_83410D90.** It rebuilds the UIN control slots from the lineups and controller codes (sub_835288C8 at 0x83410E48). It rebuilds on-ice lines from the full GameTeam records (0x83410F5C-0x83411080); only 120 B of each 0x9678-byte team is in the milestone, and the rest mirrors the FE roster store every tick. It resets physics (sub_8336AF48), the anim manager, dynamic items, the 41 PlayerAI and adaptive play, and turns sync recording on (0x834110C8). (corrected) GameModeFlags+5 (read at 0x83410DAC) skips several of these steps: sub_8340AF38 on the UIN block 0x83C85EE0 (0x83410DEC), the PlayerAI loop (0x83410E4C), the 0x83C60FB0 clear (0x83410E90) and the whole line rebuild (0x83410EEC); GameModeFlags+0x16 also skips the line rebuild (0x83410F0C). Inputs that can differ per copy: lineups, controller codes and settings, GameTeam data outside the 120 B, GameModeFlags. High (code); medium on which inputs differ in practice.

### Side findings near the faceoff

23. **HUT Arcade seed timing.** sub_82FD9A60 runs once per pass outside the tick loop. It is gated by tunable gHutArcadeMode (0x83BFC9A4+0x1D), game types 0x3EA-0x3EE, FE flow value 2 and SITCOM state 3. At the first faceoff it writes AD+0xAC from 'gsmp' once. Whether that write lands before or after the restore tick depends on each copy's pass batching. Without 'gsmp' (types 0x3EA/0x3EB) it instead uses two main-RNG draws (0x82FD9C48/0x82FD9C5C) for HUT team adjustments. (corrected) Consequence: the restore deserializes AD+0xAC (field 0xAC of the AD descriptor). On a copy whose pass ends at X, the next pass writes the 'gsmp' seed before the X+1 restore, which then replaces it with the milestone's seed (the match-setup value, since the game-start take precedes the write). On a copy that runs X+1 in the same pass as X, the 'gsmp' seed is written after the restore and survives. So HUT online copies (types 0x3EC-0x3EE) can leave the first faceoff with different gameplay seeds unless the setup seed equals the 'gsmp' seed. This split is not D10 and does not involve the main RNG. Medium.
24. **Faceoff camera and input gate.** (corrected) The camera pick sub_83433228 runs one A tick after the restore. It first clears the cut-in camera (NHLCameras vfn 0xC4 with id 0, 0x83433254). When vfn 0x10C is true it draws the main RNG (0x8343327C). If byte 0x83ACFB16 is set, draw % 3 == 0 (or the caller's flag with vfn 0x150) selects the faceoff situation camera (vfn 0x4C, ids 9/10); otherwise the vfn 0x80/0x40/0xD0 branch runs. NHLCameras vfn 0x280 (0x83462E58: cam+0x1A0 && cam+0x14), which gates UIN human input (digest-3 T28), reads only the cut-in slot, so the draw does not set it directly; the per-copy cut-in hazard is covered in a8-camera-gating.md. Medium that the draw has no direct effect; whether the vfn 0x40 branch creates a cut-in is untraced (low).
25. **Stale 0x10.** The GOOF_OFF skip barrier also uses 0x10: it sets the flag at 0x83326F50 and clears it once everyone has it (0x83326FA8). Merged records can still show everyone's 0x10 for a few records after the skip. A copy entering SYNCHING inside that window would exit the barrier at once. V1 must not identify the exit record from 0x10 alone. Low (possible, not observed).

### Conclusion

26. **D10.** D10 is not a likely cause of the 2-15 s online drift. Online restores never draw the main RNG (claims 18 and 20). It would become one for any copy whose online flag is clear, for example a headless referee started outside the online FE flow. Medium-high. The faceoff path can still split copies, but through per-copy patch timing (claim 10) and state the restore does not re-derive (F3), not through the reseed. (corrected) In HUT online the 'gsmp' write order at the first faceoff is a further split (claim 23).
27. **C1 contents.** C1 should carry the used bytes, mgr+0xC and a section-name hash. It must also:
   - write into the current `*(mgr+4)` at sub_83426430 entry and set mgr+0x10 = 0, so the swap in claim 8 cannot divert the load;
   - hash at entry, because of claim 11;
   - (corrected) be captured at the source's sub_83426430 entry, never at the take or at SYNCHING entry, because patches are enabled through SYNCHING (claim 10).

   It needs no main-RNG state. Every copy must have CommAPI vfn 0x24 true from load step 1: set INHLOnlineState byte +4 through its vfn 0x1C, or hook 0x8313A3D8. Writing 0x83AC5F70 directly is overwritten at 0x8340A6BC, before the restore in the same A tick. (corrected) On a copy without the OnlineGame service (*0x83B6DCFC null), every FE mode switch clears the byte (0x8299EC4C), so a referee must set it after its last mode switch, or hook the getter. The same pointer, with INHLOnlineState vfn 0x40, gates the team-mode frame skip (0x828A0388-0x828A03B4), so a referee without it would simulate records that clients skip (claim 6). High.

## Hooks for the probe build

Wrap each with `REX_FUNC` / `__imp__`, as src/online/sync_vote.cpp does. "Stream index" is the count of records consumed (pop in sub_8360E988).

| Function | Address | Purpose |
|---|---|---|
| sub_8360E988 | 0x8360E988 | Count consumed records (stream index) for every log line |
| sub_828A0360 | 0x828A0360 | Log skipped frames (return 1) around X and the restore |
| sub_833EB8D0 | 0x833EB8D0 | After: log byte 0x83AC5F70 (online flag) once per match and at restores |
| 0x8313A3D8 | 0x8313A3D8 | INHLOnlineState vfn 0x18; log value; override point for a referee copy |
| sub_8330C890 | 0x8330C890 | Log SITCOM old→new state with stream index (SYNCHING enter = new 2, exit = old 2) |
| sub_8330C920 | 0x8330C920 | Barrier exit; LR 0x8330D328 = SYNCHING, LR 0x83512974 = desync rewind |
| sub_8337D6E0 | 0x8337D6E0 | Entry: bytes 0x83C60F00/0x83C60F01, game sub-state (*(*0x83BFE998)+0x2C), SITCOM state (0x83C1D220) |
| sub_83410CC0 | 0x83410CC0 | After the take: index, state, mgr+0xC, used length, hash of used bytes, archive pointer |
| sub_82E292F0 | 0x82E292F0 | During take/restore: append section names (not `this`) for the section-list hash |
| sub_82E28AC0 | 0x82E28AC0 | Block patches (corrected: not every patch): index, state, sub-state, LR (wrapper), offset; re-hash after |
| sub_82E289F0 | 0x82E289F0 | Single-field patches (TeamStrategy +0x28/+0x29/+0xCC, per-player fields): index, state, LR, field offset r5; re-hash after |
| sub_83426430 | 0x83426430 | Restore entry and C1 apply point: hash `*(mgr+4)`, mgr+0xC/+0x10/+0x16, LR (0x8337D754 faceoff, 0x8340A73C rematch) |
| sub_8341C8C8 | 0x8341C8C8 | Entry/exit: AD+0xAC (0x83C875B4) and the 24-byte main RNG |
| sub_83410D90 | 0x83410D90 | After: re-hash `*(mgr+4)` (claim 11), dump UIN slot table 0x83C86230 |
| 0x82775F58 | 0x82775F58 | Main-RNG draws: count per caller LR and thread; fallback 0x82775E30 with r3 == 0x83B3A88C |
| 0x82775F68 | 0x82775F68 | Log the boot seed |
| sub_83433228 | 0x83433228 | Faceoff camera pick; also log NHLCameras vfn 0x280 (0x83462E58) each A tick near faceoffs |
| sub_82FD9A60 | 0x82FD9A60 | HUT Arcade only: log any AD+0xAC write and its index relative to the restore |

## Open questions for runtime experiments

1. D10 reduced to a check: is 0x83AC5F70 = 1 at every restore on every online copy, and is AD+0xAC after sub_8341C8C8 equal to its value inside the milestone?
2. F1: per copy, the stream index of the take, SYNCHING entry, X and the restore. Is the take ever after SYNCHING entry, and is it on the same index on all in-step copies?
3. F1/F2: which patch wrappers fire between the take and the restore, and at which index on each copy? Do the `*(mgr+4)` hashes at sub_83426430 entry match across in-step copies?
4. Is the restore at X+1 or X+2 in team modes, and how often do X and X+1 share a pass?
5. Is the used length constant per match, and does the section-name hash match across copies?
6. Main-RNG draw census during play by caller and thread. When does the ANT RandomizerFeature bind (load only, or mid-match)? Does any gameplay caller show up?
7. Does the faceoff camera pick change NHLCameras vfn 0x280, and does UIN skip input on some copies near the faceoff?
8. V1: can a copy exit SYNCHING on stale 0x10 from the GOOF_OFF skip barrier while another copy is not yet in SYNCHING?
9. Referee setup: with CommAPI vfn 0x24 forced true from load step 1, does a headless copy create the third archive, keep seeds at restores and match clients' milestones?
10. HUT Arcade: does the 'gsmp' write land before or after the first restore on each copy?

## Assumptions

- Static reading of the title-screen dump only. Runtime values (flags, sub-states, lengths) are inferred from code.
- NHLCommAPIInterface vfn 0x24 means "online game". This rests on its source (the INHLOnlineState byte set by FE mode 0x10) and its online-only uses (SITCOM_Resynch, SYNCHING bail-out, GOOF_OFF). The name of FE mode 0x10 is inferred.
- "Sub-state 2 while a presentation script runs" is taken from digest-3. (verifier) The ScriptsManager's sub-state-2 request (0x834D3170-0x834D318C) was re-traced; its wall-clock timing was not.
- Code bands (FE, render, HUT, audio, presentation) are labelled from referenced strings and earlier digests.
- Call-graph reachability follows direct calls only; vtable-dispatched callers were not traced.
- (verifier) The patch census covers direct callers of sub_82E28AC0 and sub_82E289F0. The count of 0x83AC5F70 readers comes from a linear base+offset scan and may miss a register reused across branches.
- Serialized player-object sizes come from the earlier rebuilt descriptor tables.
- The seed's time source is identified from the import thunk's use (a 64-bit value whose low word is the seed) and the port's own comment, not from the import name.

## Verification

Adversarial re-check against the image with the helper (static only). Verdicts apply to the claim as it now stands; "(corrected)" marks changed text above.

| # | Verdict | Evidence |
|---|---|---|
| 1 | CONFIRMED | Constructor sub_8341C680 zeroes +0..+0x16 and allocates 0x34-B archives with 0x55F0 buffers and slot 0; third only if lbz +0x10 at 0x8341C7E4. Load step 1 → 0x828AD0F0 → 0x828AD110; step 16 → 0x828AD240 → sub_834263B8 at 0x828A499C. |
| 2 | CORRECTED | All six sub_83379E28 call sites match. The game-over path (0x83326748) also ends in GOOF_OFF via 0x833265DC, with no take. |
| 3 | CONFIRMED | Driver at 0x8340A9B4/0x8340A8B0/0x8340A7D0 precedes SITCOM at 0x8340A9BC/0x8340A978/0x8340A7D8; take at 0x8337D724 before restore at 0x8337D750; sub-state 3 branch calls neither. |
| 4 | CORRECTED | Online skip at 0x83326E44 confirmed. sub_834D52F8 also returns true on a skip (sub_8330C9B0), on SitcomData+0x24 bit 0, or on requested sub-state 3. |
| 5 | CONFIRMED | 0x8330D2F0 set, 0x8330D300 all-slots test, 0x8330D314 clear, 0x8330D324 resynch; sub_83379EB0 stores 1 at 0x83C60F01 (debug guard 0x82E68F20 returns 0). |
| 6 | CONFIRMED | FACEOFF update skips setup while 0x83379E90 is true (0x83315C9C), sets up at 0x83315CB4, picks camera at age 1 (0x83315C98); sub_8330C830 ages +0x1C after the update; skip counter 0x828A03D4-0x828A03FC. |
| 7 | CONFIRMED | Follows from claims 3 and 6 (reasoning; medium). |
| 8 | CORRECTED | Swaps at 0x83410CCC-0x83410CFC and 0x83426464-0x8342649C confirmed; the restore swap leaves mgr+0x10 counting, so it alternates on later restores. |
| 9 | CORRECTED | sub_8337BF48 (TeamStrategy) calls sub_82E289F0, not sub_82E28AC0; sub_82E289F0 has three more callers (0x8337B98C, sub_834EA128, sub_834EA188). |
| 10 | CORRECTED | sub_8330CB90 is called right before the patch at 0x833DD9E0 and 0x833CDB94. Coach gate 0x833A65C8-0x833A662C; AD+0xA8 advanced by sub_83408670 only at 0x8340A8C0 in AI0. Per-copy sub-state timing rests on digest-3 (medium). |
| 11 | CONFIRMED | 0x83410FF4 → sub_833DCAE8 → sub_833DC6A8 (0x833DCEA4) and sub_833DC858 (0x833DCC3C) → sub_834110D8. |
| 12 | CONFIRMED | sub_83410B10 call order matches; filter at 0x83410C04-0x83410C28; BeginSection pushes (name, this) and formats `<%s this="0x%x">` (0x820CF2B8) via *0x83B6DD78. |
| 13 | CONFIRMED | Field writer sub_82E286E0 advances the cursor with no capacity test; earlier descriptor tables sum to about 19.7 KB with 56 sections (medium). |
| 14 | CONFIRMED | Only 0x82775F5C, 0x82775F70 and 0x82775F88 form 0x83B3A88C; no data words hold the draw entries. |
| 15 | CONFIRMED | Seed function has one caller (0x828B1658, value from 0x83067050); sub_82982350 writes AD+0xAC and calls srand only; netplay.cpp reseeds only in its Handshake. |
| 16 | CONFIRMED | 245 direct calls to the five entries minus 3 inside the wrappers = 242 sites in 130 functions; per-band labels and threads not re-derived (medium). |
| 17 | CONFIRMED | Time-seeded at boot; restore draw only when the flag is 0. Thread spread not re-derived. |
| 18 | CORRECTED | Store at 0x833EBA58 confirmed and the only live writer; missed: reset sub_833E1BA8 at match unload (0x828AD65C) and the online-byte clear at 0x829A24B4. |
| 19 | CORRECTED | Scan finds 33 reads of +0x10; 27 outside the gates listed. |
| 20 | CONFIRMED | lbz +0x10 at 0x8341C974 guards the draw at 0x8341C9A4 and store at 0x8341C9A8. |
| 21 | CONFIRMED | 0x8341C904, 0x8341C920, 0x8341C954 (0x833268A8 = whistle(−1)), 0x8341C984; vfn 0x68 slot 0x82168260 holds 0x833FBEA0, a bare blr. |
| 22 | CORRECTED | Calls confirmed (0x83410E44, 0x83410E48, 0x83410DE8, 0x834110C8); GameModeFlags+5 and +0x16 skip parts. |
| 23 | CORRECTED | Gates at 0x82FD9B2C-0x82FD9BB0, 'gsmp' path 0x82FD9BC8-0x82FD9C00, draws at 0x82FD9C48/0x82FD9C5C confirmed; consequence for AD+0xAC added. |
| 24 | CORRECTED | 0x83433254 clears the cut-in; the draw picks between camera branches; vfn 0x280 reads only cam+0x1A0/+0x14. |
| 25 | CONFIRMED | 0x83326F50 set and 0x83326FA8 clear; SYNCHING tests all-0x10 on its first update (0x8330D300). Low; not shown to occur. |
| 26 | CONFIRMED | Follows from 18 and 20; rests on every online mode passing FE mode 0x10, the only set-to-1 site (medium-high). |
| 27 | CORRECTED | Capture point tightened (claim 10); referee caveats added for the mode-switch clear and the frame-skip pointer. |
