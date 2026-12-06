# A8: camera gating of human input (static)

Static reading of the dumped game image only; nothing was run. `cam` is the NHLCameras object at *0x83B6DD00 (vtable 0x82233598). "Tick" means a 60 Hz sim frame; AI0, AI1 and UIN run on A ticks only. Confidence is given per claim as (high), (medium) or (low).

## Question

What does NHLCameras vfn 0x280 return, and what state does it depend on? Exactly when does UIN (sub_8351C178) skip human input because of it? Would a copy with no local player, or with a broadcast/TV camera (the state+0x430 override), answer differently from players' copies on the same tick? Also: the pad[9] camera yaw (vfn 0xF4, vfn 0x214, sub_8360BB28), the camera-relative control settings (the 0x83AFF578 list), and every other place where camera state reaches gameplay. Conclude with what a slotless copy (server or spectator) must do to read inputs exactly as players' copies do.

## Answer

vfn 0x280 (0x83462E58) means "a cut-in camera is live": cam+0x1A0 (cut-in id) != 0 and cam+0x14 (cut-in object) != 0. Only vfn 0xC4 creates that camera. UIN returns at once, with no human input for any skater, on every A tick where it is true.
That happens during stoppage cut-ins: the pre-faceoff camera (about the first 75-89 A ticks of FACEOFF with image tunables, or until the puck drop if that comes first), fight cuts and goof-off cuts. During live play AI1 destroys the camera every tick, so only the first GAME_ON tick can still be gated.
(corrected) Nearly all inputs are sim state, but two are per copy. A copy whose own gameplay camera is Broadcast (id 5) or TrueBroadcast (id 0xB) never gets the pre-faceoff cut-in, so its UIN reads input on ticks where other copies skip it. The kill flag +0x1C8 is set and cleared by ScriptsManager shot items, whose step timing reads the guest timer (per digest-3). Render-thread writers (vfn 0x28 and replay playback) add timing races (findings 4, 5).
(corrected) Building and updating a cut-in also draws the main RNG on the sim thread, so the camera choice changes main-RNG draw counts even with no input (finding 17).
A copy with no local player answers like a player copy with a non-broadcast camera. The +0x430 TV override does not change the answer. Picking the Broadcast/TrueBroadcast profile camera does.
pad[9] and camera-relative stick reading are safe: pad[9] travels in each player's record, and the camera-relative switches are constant 1 on every copy.
(corrected) A slotless copy must feed pad[9] verbatim and keep its requested camera out of {5, 0xB}. A broadcast look needs a hook on sub_834665C0, because +0x430 is refreshed right before every camera build. To be exact on every tick, all copies need one shared patch with two parts: cut-in creation must not depend on the camera choice (0x834C6DA4), and UIN's gate must depend on sim-thread state only (finding 22).

## Findings

**The predicate**

1. vfn 0x280 = 0x83462E58, a leaf without a .pdata entry. It returns 1 only when dword cam+0x1A0 is non-zero and cam+0x14 is non-null. *0x83B6DD00 is the 0x300-byte object built by sub_83462C68 (stores the vtable at 0x83462CB0). sub_828B0720 allocates and registers it (0x828B0880-0x828B08D4). (high)

2. NHLCameras holds four camera slots. (high)
   - +0x14: the cut-in camera. Its id is at +0x1A0, its target at +0x218 and its age at +0x3C.
   - +0x18: the situation camera, id at +0x1A4. vfn 0x4C (sub_83468790) creates it, for example the faceoff views 9 and 10; vfn 0x50 (sub_83434658) destroys it.
   - +0x248: the main camera. The current id is at +0x1C0, the requested id at +0x1BC, a pending request at +0x1F0 and the previous id at +0x1C4.
   - +0x24C: the split camera (vfn 0x29C).

   The factory sub_834616A0 has exactly two callers: sub_834672F8 (slots +0x18, +0x248, +0x24C) and vfn 0xC4 (slot +0x14). Camera ids come from the jump table at 0x8222ED68: 1-0x17 gameplay, 0x18-0x20 Camera_CamGeneric, 0x23-0x27 CameraGeneric_Static, 0x28 and up replay.

3. vfn 0xC4 = sub_834677A0(id, target, extra, mode) is the only creator of the cut-in. (high)
   - Non-zero id, under the lock: it sets +0x218 = target. A non-zero *0x83C927D0 replaces the id (0x834678A4). Then +0x1A0 = id (0x834678B4), and the factory builds the camera into +0x14 (0x834678D8).
   - Id 0: it destroys +0x14 (0x8346793C) and sets +0x1A0 = 0.
   - The same id and target again does nothing.
   - Two debug overrides are inert in the image: a non-negative *0x83AD0584 replaces the target (0x834677CC; value -1), and *0x83C927D0 is 0. Neither can make +0x1A0 zero.
   - The id-0 destroy runs without the camera lock. After a build, vfn 0xC4 runs the new camera's vfn 8 (update) twice (0x834678E4-0x83467900).

4. Other writers of the two fields. (high; the meaning of AD+0xC9 is medium)
   - The init routine sub_83454748 zeroes both (0x834547D0, 0x834547D4).
   - vfn 0x34 = sub_83467988 destroys +0x14 but leaves +0x1A0. AI1's post-update sub_83402BC8 runs it (0x83402C34) on every A tick in every sub-state.
   - vfn 0x34 kills the camera when vfn 0x25C is true or AD(0x83C87508)+0xC9 == 0 (sub_833FB660). vfn 0x25C (slot 0x83463230, a branch to sub_834343A0) is true when +0x1C8 is set, or when +0x28 is set while the main camera is a replay type (+0x1C0 >= 0x28) and vfn 0x260 is false. While the cut-in lives, vfn 0x34 runs its vfn 8 (update) every A tick (0x83467A34).
   - The kill flag +0x1C8 (added). Its sim-thread writers follow ScriptsManager timing, and some writers run on the render thread (finding 5).
     - Set by vfn 0x9C (leaf 0x83434230). Callers: ScriptItemShot start sub_8346CB80 (0x8346CBB8; class vtable 0x8223392C, built by the 'ScriptItemShot' factory sub_834C6070), and vfn 0x64 when the saved copy +0x1C9 is set.
     - Cleared by vfn 0x44 (leaf 0x83462E48, also clears +0x1C9). Callers: ScriptItemShot end sub_8346A9C8 (0x8346AA10) and script end sub_834D2630 (0x834D2974).
     - Cleared by vfn 0x64 (sub_83454B88) unless +0x1C9 is set or a fight branch applies (0x83454C3C). Sim-thread callers: AI0 sub-state 4 every A tick (0x8340A750), POSTFIGHT enter sub_833268B0 (0x833268E0) and script end (0x834D298C).
     - Cleared by sub_834674D8 (see finding 5). vfn 0x84 (sub_83467700) and vfn 0xB8 (sub_83467690) move +0x1C8 into +0x1C9 and clear it.
     - The shot items run inside the ScriptsManager. Per digest-3 (T19 and the B-tick notes), its step timing reads the guest timer, so a live cut-in can be killed on different ticks on different copies while a shot runs. (medium)
   - AD+0xC9 is a stoppage flag:
     - cleared at GAME_ON enter (sub_83323B10 calls 0x8346F688);
     - set by stoppage paths (0x8346F6A0, called from sub_8331E470, sub_83326280 and sub_833274E0);
     - also cleared from sub_83369108 and sub_833761F8, which were not traced.

5. Render thread. vfn 0x28 = sub_83467E18 runs from render task sub_83612350 through sub_8361D068 (0x8361D1A0). (medium-high)
   - The task holds the GameContainer lock (0x82FEC178), but the sim pass never takes that lock: its only other user is an FE function, sub_829A2258.
   - It zeroes +0x1A0, but not +0x14, when the pending request +0x1F0 is a generic id 0x18-0x27 (0x83467FF8-0x83468018). That store is outside the camera lock 0x82FEC198, so it can land anywhere inside a sim tick, even between AI0's set and UIN's read.
   - +0x1F0 is written by vfn 0xD4 (0x83434650). Callers: the script function "SetCamera" (sub_834626B0 to sub_83433680, registry entry 0x83AD08CC), and vfn 0x94 when its defer flag is set.
   - The same render pass can run sub_834674D8 (set main camera), which clears the kill flag +0x1C8.
   - (added) sub_8361D068 runs these calls only while byte 0x83BFE993 is set. A load step sets it (sub_828AD300, 0x828AD3F4) and FE sub_829A2258 clears it, so it holds for the whole match.
   - (added) The same task first runs the replay controller sub_83363B60 (0x8361D0F0). That controller calls cameras vfn 0x84 (0x83363FC8), which saves +0x1C8 into +0x1C9 and clears it, and vfn 0x64 (0x83364344), which restores or clears it. These are render-thread writers of the kill flag during instant replays.
   - (added) vfn 0x2C (sub_83468230, called at 0x8361D1EC) updates the main, split and situation cameras on the render thread. sub_83467420 runs camera vfn 8 for each one.
   - The tick on which any of these effects lands depends on render timing and pass batching.

**When UIN skips**

6. The UIN gate. (high; the exact roles of the buffers are medium)
   - AI1's gameplay update sub_83402CD0 calls sub_8351C178 once per A tick (0x83402D88).
   - sub_83408308 runs that update only in game sub-states other than 0, 2 and 3 (sub-state at +0x2C of *0x83BFE998). Per digest-3, AI1 also requires game+0x38 != 5.
   - UIN zeroes dword 0x83CC6518 (0x8351C1A4) and calls vfn 0x280 (0x8351C1AC). If the result is true it returns (0x8351C1BC).
   - Skipped: the loop over the 15 on-ice skaters (0x83C1D124). It reads each human skater's NHLController (sub_8360D598, sub_8360CDF0-sub_8360CF10) and updates the stick histories 0x83CC41A0-0x83CC41DC, the per-slot data at 0x83CC54A0 and the rest of the 0x83CC6518 block (flags at +0xE6).
   - Not skipped:
     - the pad apply into the NHLController records (sub_8360E7D8 / sub_8360E988, outside the modules), including the heading at +0x58;
     - gameplay code that reads controllers directly through skater+0x22C.

7. Order within a tick. (high)
   - AI0 runs SITCOM (sub_8330C830, 0x8340A978), then the cut-in dispatcher sub_834CE6A8 (0x8340A990), then cam vfn 0x30 (0x8340A99C).
   - AI1 then runs UIN, then cam vfn 0x34.
   - So UIN on tick N sees a cut-in created on tick N, and a kill done at the end of tick N-1. On the first GAME_ON tick, UIN still sees a cut-in that survived FACEOFF.
   - The ScriptsManager reads vfn 0x280 later, in the B tick (finding 15). It also reads it on A ticks while a script is being force-advanced (sub_834D51B8, finding 15).

8. Setters with a non-zero id all run on the sim thread. (medium-high)
   - The dispatcher sub_834CE6A8 runs only in sub-state 1, and only if GameModeFlags (0x83AC5F60)+0xF is set, +0x13 is clear and sub_83403848() is false.
     - +0xF is rebuilt from the game type every AI0 tick (sub_833EB8D0, 0x833EBCB8).
     - +0x13 = online and INHLOnlineState mode in {7, 8, 9} (NHLCommAPI vfn 0x34 = 0x83146068, then 0x8313A380).
   - The dispatcher's branches:
     - (a) FACEOFF (SITCOM state 3): sub_834C6C90, the pre-faceoff camera.
     - (b) fights (sub_833B8110(1)): sub_834C7558 cuts in at gFightEndTicksRemainingFirstCut / SecondCut (133 / 66 in the image).
     - (c) GOOF_OFF (state 5): sub_834CD5C0.
   - An event callback, sub_834C87B8 (static object 0x83CB3A48), also cuts to the camera's focus player (+0x244) when no cut-in is live.
     - (added) It listens for GameEvent::PostWhistleBehaviorOver (name 0x8219F4A0, registered at 0x834C5720). The GOOF_OFF update sub_83326AC8 posts that event (0x833270A8) through the message dispatcher.
     - "No cut-in" is tested through +0x1A0 (vfn 0x144). The focus player comes from vfn 0xBC, whose callers take it from the UIN block (0x83C85EE0 +0x1CC/+0xB74), not from the local slot.
     - Whether the dispatcher delivers the event synchronously on the sim thread was not traced. (medium)
   - The GOOF_OFF cut-in sub_834CD5C0 and the fight cut-in never read the camera id (no vfn 0x1E8 or 0x1CC call).
   - The ids are generic cameras. Variants are chosen with the main RNG (sub_834C6BA0, which always returns 0x18, 0x19, 0x1E or 0x20, and sub_834C6C90). Every variant is non-zero, so the variant never changes vfn 0x280.

9. Clearers on the sim thread. (high)
   - FIGHT enter sub_8330D0C8 (0x8330D164) and fight start sub_833275C0 (0x83327A50) clear a live cut-in.
   - The faceoff camera setup sub_83433228 clears unconditionally (0x83433254). FACEOFF update sub_83315BD8 calls it at state age 1, or when sub_833FBB58() is true.
   - sub_834C6C90 clears at its timeout (0x834C6D3C).
   - The SITCOM table at 0x83AA5B20 holds {enter, update, exit, name} per state.

10. The pre-faceoff window, from sub_834C6C90. SitcomData is 0x83C1D220: state age at +0x1C, flag byte at +0x16. (high for the logic; medium for the tick count)
    - (corrected) The age counts A ticks. The driver sub_8330C830 runs the state update and then increments +0x1C (0x8330C878). The state setter sub_8330C890 resets the age to 0 and runs the new state's update at once (0x8330C8FC-0x8330C914). The driver is called only from AI0's update (0x8340A7D8, 0x8340A978, 0x8340A9BC) and from an alternate update sub_8340A4C8, which is reached only through a vtable at 0x821F0D14. So the dispatcher normally sees age 1 on the first FACEOFF tick. The milestone restore's direct set (0x8330CB70, called from sub_83410D90: state 3, age 0) also leads to age 1 at the first dispatch.
    - It acts only while +0x16 == 0.
    - While age < T, it creates a cut-in if none is live. T is gTicksForPreFaceoffCam, AI/Sitcom record 0x83CBA9EC, value 60 in the image. "Live" is tested through vfn 0x144 = &+0x1A0.
    - From age T on, it clears the cut-in once age > T + 15 + (s mod 15). s is the elapsed game seconds that sub_83475E08 computes from the AD clock, so it is sim state.
    - The setup at age 1 clears the cut-in and the dispatcher re-creates it on the same tick.
    - Result: with image tunables, each copy that creates the cut-in skips human input from dispatcher age 1 through age 75 + (s mod 15). That is 75-89 A ticks, about 2.5-3.0 s.
    - (added) If the puck drops first, GAME_ON enter clears AD+0xC9, and the first GAME_ON tick is the last gated one (finding 7). The FACEOFF setup is skipped while *0x83C952C4 is non-null with +0x58 set (0x83315C14-0x83315C2C).

**Per-copy inputs**

11. The deciding per-copy input is the requested camera id. (medium-high; that it changes sim results is unverified)
    - The target +0x70 of the director object 0x83CB23E8 is reset to -1 by sub_834C2BD0 (0x834C2C0C). The milestone path calls that reset (sub_8341CA80+0x1E0, then sub_834C3960).
    - With a non-player target, sub_834C6C90 creates no cut-in when:
      - vfn 0x1E8 (+0x1BC) is 5 or 0xB (test at 0x834C6DA4-0x834C6DBC); or
      - near center ice (|coordinate| <= 7.77, at 0x83CB3C50), sub_8330D680() is true.
    - +0x1BC is the copy's own profile camera. sub_83454588 maps the options:
      - 0-2 (BAP) to 6;
      - 3-7 (Action, Ice, Classic, Overhead, Broadcast) to 1-5;
      - 8 (TrueBroadcast) to 0xB;
      - 9 and up (Custom) to 8.
    - The FE applies the option through vfn 0x58 (sub_834633B0, called from sub_829F97F8), reading the settings block 0x83BEF4E0. vfn 0x58 calls sub_83454668 and then sub_83454588, which writes +0x1BC, and it sets +0x1FF.
    - (corrected) vfn 0x28 does not re-apply +0x1BC. On its +0x1FF path it maps the option, copies the result into the current id +0x1C0, and restores +0x1BC (0x83467E9C-0x83467ED0).
    - (added) Other writers: init sub_83454748 sets +0x1BC = 2 (0x83454814). vfn 0x68 (leaf 0x834340A0; it also sets +0x1FD) and vfn 0xCC (sub_834340B0) are called only from practice and drill code (sub_833EC238, sub_834795D0, sub_834820E0 and the 0x8351 band).
    - (corrected) Players who mix broadcast and non-broadcast cameras already disagree here. This matters if a human presses during the window. It can also matter with no input at all, through the main-RNG draws of the cut-in camera (finding 17).

12. Per-copy inputs that only pick the variant: vfn 0x148 (end orientation, which shootout_camera.cpp shows can differ between copies) and the main RNG. (high)

13. The TV override. (high for the factory; medium for the RNG side effect)
    - The camera state is 0x83C92830 (pointer at 0x83C9152C). The factory reads byte state+0x430 (0x834616E4). For ids 1-0x15, except 9, 10 and 0xE-0x11, it builds Camera_GameplayBroadcastTV (ctor sub_834443D8), the same class as id 0xB.
    - sub_834665C0 refreshes the byte from cam+0x29 (vfn 0x10C, 0x83466D2C). sub_834672F8 sets cam+0x29 when the game type is 0xB.
    - The override changes only which class is built. +0x1A0 and +0x1BC are unchanged and +0x14 is still non-null, so vfn 0x280 is unchanged.
    - The id overrides behave the same way: state+0x37C and +0x380 (copied from 0x83C927B0/B4) and 0x83C927D0.
    - Side effect: cam+0x29 also makes the faceoff setup draw the main RNG once (0x8343327C).

14. No local player. Nothing on the vfn 0x280 path reads the local slot (0x83D18BF1), the lineup codes or a local player. A slotless copy matches player copies whenever its +0x1BC passes the 5/0xB test the same way, and the races in findings 4 and 5 land on the same ticks. A copy that never runs the FE camera apply keeps the init value 2, which passes. (medium)

**Other camera-to-gameplay paths**

15. ScriptsManager. In the B tick, update sub_834D2A00 checks for a live cut-in (0x834D2AB8) plus a GOOF_OFF condition (sub_83316278). It then ends the script through sub_834D2630, which writes the current game's requested sub-state +0x30 = +0x38 (0x834D2884-0x834D288C). That write is sim-visible. (medium)
    - (added) The read needs the script's item index +0xE0 to be 0, a one-item script whose item has type 2, and +0x3F0 equal to smLogoFlyStartupTimePostWhistleIn30HzFrames.
    - (added) The same script end zeroes agent+0xA8 for all 44 agents (0x834D2730) and calls cameras vfn 0x44 and vfn 0x64(0), which clear +0x1C8.
    - (added) sub_834D2A00 also runs on A ticks: force-advance sub_834D51B8 calls it 20 times. Callers are the milestone path (0x8341CC3C), sub_8330D1E0, sub_834D52F8+0x168 (reached from PRE_FACEOFF, STORYTELLER and AI0 sub-state 3) and FE sub_829F1318.

16. A script-step class (vtable 0x8222F0EC; vfn 0x30 = sub_83436058) uses vfn 0x280 to pick between two thresholds: smLogoFlyStartupTimePostWhistleIn30HzFrames and smLogoFlyStartupTimeIn30HzFrames. Both are 40 in the image, so there is no effect with image tunables. (medium)

17. (corrected) Camera code draws the main RNG (0x83264378, ranged form 0x83264380) on both threads. (high for the draw sites; medium for the impact)
    - Sim-thread draws in the selection code: sub_83433228 (under +0x29), sub_834C6BA0, sub_834C6C90's player branch, sub_834C7218 and sub_834CE470.
    - Sim thread, cut-in camera (added). Every Camera_CamGeneric build (ctor sub_834608D0, ids 0x18-0x20, which covers every cut-in id) draws once at 0x83460E90, because every path joins at 0x83460E40. Some modes draw a second time.
    - Its update sub_83461070 calls the shake helper sub_83433080 (0x83461368), which draws three times whenever its interval has elapsed (0x834330F8-0x83433160). That update runs from vfn 0xC4 (twice) and from vfn 0x34 (every A tick).
    - So a Broadcast/TrueBroadcast copy that skips the pre-faceoff cut-in draws fewer main-RNG values than other copies, even with no input.
    - Render thread (added): vfn 0x28 rebuilds the main camera (sub_834672F8 and the factory), and the ctors for ids 0x21, 0x2A, 0x56, 0x57 and 0x5F draw (sub_83449C30, sub_8345E800). vfn 0x2C runs camera updates there too.
    - Per digest-3, the milestone restore reseeds AD+0xAC from the main RNG at every faceoff (0x8341C9A4). If that reseed is live online, the main RNG must be taken out of the sim (D10) whatever the A8 gate does. The camera-choice difference is then one more source of divergence.

18. Census and remaining paths. (medium; not every site was read)
    - A register-tracking scan finds 504 INhlCameras virtual calls in 197 functions.
    - A raw scan of the whole image for slot-0x280 virtual calls finds exactly the five sites cited in findings 6, 9, 15 and 16. Slot-0x144 calls in the 0x833-0x834 bands are only the four cut-in setters.
    - Apart from findings 6 and 15-17, the gameplay-band sites write camera state from sim state and do not read it back. They include: AI0 vfn 0x30 (it writes only camera fields and 0x83C927BA-BC; in the fight-first-person case it calls sub_834674D8) and vfn 0x64 in sub-state 4; AI1 vfn 0x34; the SITCOM enter functions; the milestone path; and the practice presets in the 0x8351 band.
    - (corrected) vfn 0x64 (sub_83454B88) has three branches, not a set followed by vfn 0x40. If +0x1C9 is set, it calls vfn 0x9C, which sets +0x1C8. Otherwise, in a fight with byte 0x83CB6F54+0x1D set, it calls vfn 0x98. Otherwise it calls vfn 0x40 and clears +0x1C8, +0x1C9 and +0x1CE-+0x1D0.
    - The rest are camera classes (0x8343-0x8346), replay (0x8335-0x8337, display only per digest-2a), presentation (0x834C-0x834D) and FE code.

**pad[9] and camera-relative controls**

19. Producer. (high)
    - sub_8360BB28 returns the byte of vfn 0xF4(controller) / 2π × 256 (constants 0x83AFF568 = 2π and 0x83AFEF3C = 255, plus 1).
    - vfn 0xF4 (sub_83434920) goes through vfn 0xF8 (sub_834553D8). That takes the camera yaw from:
      - a debug fixed vector (0x83C927C5);
      - an external camera service (0x8289F5E0);
      - the cached +0x2A0/+0x2B0 while +0x1F4 is set;
      - or the live camera matrix.
    - It is written only when vfn 0x214 (sub_83434750: main camera +0x248 exists) is true, otherwise 0. It is written only for local pads: in the record build sub_8360FB10 (0x8360FB70) and in the local controller copy sub_8360F950 (+0x2D).
    - A slotless copy never produces it.
    - (added) sub_8360F950 also writes the live yaw into slot 1 (+0x2D) for local codes at main-frame start, and sets the current-slot index +0x10 = 1. A mode-1 read made before the frame's records are applied therefore sees this copy's live yaw. This is digest-3's "possible unsynchronized input window". Per digest-3, UIN runs inside the tick, after that frame's apply. (medium)

20. Readers. (high)
    - sub_8360D068 and sub_8360CF70 in mode 1 measure the stick angle against pad[9] of the controller's record (+0x1D). Mode 0 uses 127.5 instead.
    - Most gameplay call sites pass a constant:
     - mode 1 at about 22 sites through sub_8360DEA0 / sub_8360DF08 and directly;
     - mode 0 in sub_83336000 and at two UIN-band sites.
   - About a dozen pass one of the global bytes in finding 21 or a caller's argument. Not all of those were traced.

21. Camera-relative settings. (high; mapping names to bytes by position is medium)
    - The list at 0x83AFF574-0x83AFF5D0 registers six script functions: Set_Controller_LockRA, Skating-, Passing- and HittingCameraRelative, PassingStick and HittingStick.
    - All six use sub_8351BA80, which reads its argument (sub_827015A0) and throws it away.
    - Bytes 0x83AFEF30-0x83AFEF35 are 1. The static initializer 0x83919EE8 sets 0x30-0x34; no other writer exists.
    - Readers use them as the mode: 0x83AFEF31 at 0x83521F60, 0x83AFEF32 at 0x8351F1B4, 0x83AFEF34 through 0x8360BB00.
    - So camera-relative skating, passing and hitting are always on, the same on every copy.

**Conclusion: what a slotless copy must do**

22. A slotless copy must do the following. (medium)
    - (a) Feed each player's pad[9] verbatim from the records. Never synthesize it or pre-rotate sticks.
    - (b) (corrected) Keep its requested camera +0x1BC out of {5, 0xB} by using a non-broadcast profile option.
      - For a broadcast look, hook sub_834665C0 and force state+0x430 = 1 after it returns. Writing the byte from outside does not work: vfn 0xC4 (0x834678C4) and sub_834672F8 (0x834673FC) both refresh it from cam+0x29 immediately before the factory reads it.
      - Leave cam+0x29 alone. sub_834672F8 recomputes it from the game type on every build (0x8346737C), and it adds a main-RNG draw (finding 13).
    - (c) Run the full sim path that sets and clears cut-ins (AI0, the SITCOM table, the milestone path, AI1's vfn 0x34, the ScriptsManager shot items) with the same game type and online mode word.
    - (d) (corrected) To be exact when players mix cameras, and against the timing inputs of findings 4 and 5, all copies need one shared patch with both parts below. A shadow flag alone is not enough: a Broadcast copy never calls vfn 0xC4 for the pre-faceoff cut-in, so its flag would never be set.
      - Part 1: make the test at 0x834C6DA4 constant (for example, never skip), so every copy builds the same cut-ins. This also equalizes the cut-in main-RNG draws.
      - Part 2: UIN's gate (0x8351C1AC) and the ScriptsManager read (0x834D2AB8) use a sim-only shadow flag. vfn 0xC4 sets it for a non-zero id. vfn 0xC4(0), or vfn 0x34's AD+0xC9 kill, clears it. It must ignore the +0x1C8 and replay kill branches and the render thread's +0x1A0 zeroing.
    - (e) (corrected) A headless copy that never runs render task sub_83612350 does not get a stuck kill flag. +0x1C8 is cleared on the sim thread by vfn 0x64 (AI0 sub-state 4 every A tick, POSTFIGHT enter, script end) and by vfn 0x44 (shot and script end) (finding 4).
      - What the headless copy loses is the render-side effects: the +0x1A0 zeroing for pending generic SetCamera ids, and the +0x1C8 writes by sub_834674D8 and by replay playback. These are timing races on player copies anyway, and part 2 of (d) removes their effect on UIN.
      - Per digest-3, with no render thread object 0x8345AA48 runs render tasks synchronously on the sim thread. A server that keeps them would run these writes at deterministic points instead.

## Hooks for the probe build

| Function | Address | Purpose |
|---|---|---|
| UIN | sub_8351C178 | Per A tick: tick (AD+0xA8), vfn 0x280 result, cam+0x1A0, cam+0x14, SITCOM state and age, sub-state |
| Cut-in set/clear (vfn 0xC4) | sub_834677A0 | Caller, id, target, mode, thread id, tick; +0x1A0 before and after |
| Cut-in kill (vfn 0x34) | sub_83467988 | Whether +0x14 was destroyed; +0x1C8, AD+0xC9, vfn 0x25C |
| Render camera update (vfn 0x28) | sub_83467E18 | Render thread: +0x1A0 zeroing, +0x1F0, +0x1FD/+0x1FF, and the sim tick at that moment |
| Set main camera | sub_834674D8 | Thread and tick of every +0x1C8 clear |
| Pre-faceoff cut-in | sub_834C6C90 | Director +0x70, vfn 0x1E8 (+0x1BC), branch, age, T, set or clear |
| Cut-in dispatcher | sub_834CE6A8 | GameModeFlags +0xF/+0x13, sub_83403848(), SITCOM state |
| Profile camera to id | sub_83454588 | Option and resulting +0x1BC, per copy |
| Script end | sub_834D2630 | +0x30/+0x38 writes, with vfn 0x280 at 0x834D2AB8 |
| Pad yaw | sub_8360BB28 | Controller and yaw byte (players), to compare with the decoded records |
| Record pad build | sub_8360FB10 | pad[9] per local pad, plus the vfn 0x214 result |
| Kill-flag clear/restore (vfn 0x64) | sub_83454B88 | Caller, thread, branch taken, +0x1C8/+0x1C9 before and after |
| Shot item start / end | sub_8346CB80 / sub_8346A9C8 | Tick and thread of each +0x1C8 set (vfn 0x9C) and clear (vfn 0x44), per copy |
| Replay controller | sub_83363B60 | Render-thread vfn 0x84 / vfn 0x64 calls and the sim tick at that moment |
| Cut-in camera build | sub_834608D0 | Id, thread, tick; main-RNG state before and after (0x83B3A88C) |
| Main RNG | 0x83264378, 0x83264380 | Caller and thread of every draw, to set against D10 |
| Patch point (d) part 2 | 0x8351C1AC, 0x834D2AB8 | Replace the vfn 0x280 calls with the sim-only shadow flag |
| Patch point (d) part 1 | 0x834C6DA4 | Make the camera test constant on all copies |

The leaf vfns 0x280 (0x83462E58), 0x9C (0x83434230), 0x44 (0x83462E48), 0xD4 (0x83434650) and 0x68 (0x834340A0) have no .pdata entry. Check that the recompiler emitted them as functions before hooking them by name. Otherwise read the fields at their callers.

## Open questions for runtime experiments

1. A8 as planned: log vfn 0x280 every A tick on two player copies and on a slotless copy, and record each copy's +0x1BC. The prediction: identical on every tick unless some copy's +0x1BC is 5 or 0xB.
2. Does the window change results? Use one Broadcast copy and one Action copy. Run once with no input, comparing the main-RNG state and AD+0xAC after the next milestone. Run once with a human pressing during the pre-faceoff window, comparing digests after the puck drop. A positive result is a candidate cause of the "2-15 s into play" drift.
3. In online play, does the render-thread +0x1A0 zeroing, or any render-side +0x1C8 write (sub_834674D8, replay playback), ever land while a cut-in is live? Look for SetCamera scripts, deferred vfn 0x94 calls and instant replays.
4. (corrected) The SITCOM age counts A ticks statically (finding 10). Check the window length in ms at runtime.
4a. Is a ScriptItemShot ever running while a cut-in is live, and do copies agree on the tick it starts and ends?
5. What INHLOnlineState's mode word holds in modes 1, 3, 5 and 6 (is +0x13 ever 1?), and what GameModeFlags+0xF is online.
6. Online tunable overrides (gps.big) of gTicksForPreFaceoffCam, the fight-cut ticks and the logo-fly frames.
7. Is the director target +0x70 ever a player at a faceoff, after the -1 reset?
8. Main-RNG draws by camera code per copy, logged together with D10.

## Assumptions

- The image is the title-screen dump. Tunable values are image values and may be overridden online (gps.big).
- SITCOM state indices follow the table at 0x83AA5B20 (PRE_GAME = 0, FACEOFF = 3, GAME_ON = 4, GOOF_OFF = 5, FIGHT = 7).
- INHLOnlineState's mode word (0x83C172E0+4) uses OSDK_gameMode numbering (1, 3, 5, 6), so GameModeFlags+0x13 is 0 in RinkSide's modes.
- AD+0xC9 means "play stopped"; this is inferred from its writers.
- The profile option names follow digest-1b C15's order, and they match the id mapping in sub_83454588.
- SITCOM age counts A ticks (30 Hz). This is now shown statically (finding 10), as long as the alternate update sub_8340A4C8 does not run in online play.
- The verifier read the dispatch of GameEvent::PostWhistleBehaviorOver and the script-step timing only as far as digest-3 does.
- Cross-references come from a heuristic scan. Every call site cited above was read directly.

## Verification

An adversarial re-check against the image. Every claim was re-read at the cited addresses; nothing was run.

| Claim | Verdict | Evidence |
|---|---|---|
| 1 | CONFIRMED | Vtable slot 0x82233818 holds 0x83462E58, which returns +0x1A0 != 0 and +0x14 != 0. The ctor stores vtable 0x82233598 (0x83462CB0); 0x300 bytes are allocated at 0x828B0880 |
| 2 | CONFIRMED | The factory has exactly two callers (0x8346740C, 0x834678D8). sub_834672F8 is handed +0x18, +0x248 or +0x24C. Jump table 0x8222ED68 decoded: 0x18-0x20 CamGeneric, 0x23-0x27 GenericStatic |
| 3 | CONFIRMED | 0x834678A4, 0x834678B4, 0x834678D8 and 0x8346793C read as stated. Added: inert debug overrides, id-0 path takes no lock |
| 4 | CONFIRMED | Kill test in sub_83467988; sub_833FB660 returns AD+0xC9 != 0. The only AD+0xC9 stores are 0x8346F688 and 0x8346F6A0, with the cited callers. Added: kill-flag +0x1C8 writers |
| 5 | CONFIRMED | Store at 0x83468018 comes before the lock at 0x83468024. Lock 0x82FEC178 has two callers only (0x829A23E0, 0x8361244C). Added: replay-controller writers. Overlap with a tick is possible, not shown |
| 6 | CONFIRMED | 0x8351C1A4 zeroes the dword; the call at 0x8351C1AC branches to the epilogue 0x8351C8F4; the only caller is 0x83402D88; sub_83408308 runs only in sub-states other than 0, 2 and 3 |
| 7 | CONFIRMED | AI0 order 0x8340A978, 0x8340A990, 0x8340A99C. Module tick sub_83438728 runs Update, then PostUpdate. Added: ScriptsManager also runs on A ticks |
| 8 | CONFIRMED | Gates at 0x834CE6C8-0x834CE6F4. +0x13 is CommAPI slot 0x34 (0x8216822C), which calls OnlineState slot 0x3C = 0x8313A380 (0x821673C4). Tunables 133 and 66 read. Added: event identity |
| 9 | CONFIRMED | 0x8330D164 and 0x83327A50 run only when vfn 0x280 is true; 0x83433254 runs always; FACEOFF update calls the setup at age 1 or when AD+0x1B0 == 0xEE |
| 10 | CORRECTED | Logic confirmed (0x8330D758, 0x83316240; T = 60 at 0x83CBAA14). The age-unit assumption is now shown from the driver and setter; window restated as dispatcher ages 1 to 75 + (s mod 15) |
| 11 | CORRECTED | vfn 0x28 restores +0x1BC (0x83467ED0) and does not re-apply it. The impact needs no human input (main RNG, finding 17) |
| 12 | CONFIRMED | vfn 0x148 = 0x83463040 returns +0x1CB or +0x1CA. Both variants (0x19, 0x1A) are non-zero |
| 13 | CONFIRMED | 0x834616E4, 0x83466D2C, 0x8346737C and 0x8343327C read. Jump case 0 skips the store, so the TV camera stays in +0x14 |
| 14 | CONFIRMED | No local-slot or lineup read on the set, kill or read paths (medium). Added: init +0x1BC = 2 |
| 15 | CONFIRMED | 0x834D2AB8 and 0x834D2884-0x834D288C read. Added: extra conditions, script-end side effects, A-tick force-advance |
| 16 | CONFIRMED | Vtable 0x8222F0EC slot 0x30 is sub_83436058. The 0x83CB5718 and 0x83CBA53C values are both 40 |
| 17 | CORRECTED | Strengthened: the cut-in ctor (0x83460E90) and the shake helper (0x834330F8) draw the main RNG on the sim thread. Replay-camera ctors draw on the render thread |
| 18 | CORRECTED | vfn 0x64 is a three-way branch (0x83454B98-0x83454C50), not a set followed by vfn 0x40. Census re-run: 504 sites in 197 functions; 5 slot-0x280 calls in the whole image |
| 19 | CONFIRMED | 0x8360FB4C zeroes pad[9]; 0x8360FB70 stores it when vfn 0x214 is true; constants 2π and 255. Added: slot-1 live yaw (0x8360F9F0-0x8360FA64) |
| 20 | CONFIRMED | Mode 1 reads +0x1D of the current slot, any other mode uses 127.5. Samples: sub_83336000 uses mode 0 three times, sub_8360E5B0 uses mode 1. The full per-site count was not redone |
| 21 | CONFIRMED | All six list entries point to sub_8351BA80. Bytes 0x83AFEF30-35 are 1; the only stores are the static init (0x83919EFC-0x83919F28); every other reference is a load |
| 22 | CORRECTED | (b) There is no window to rewrite +0x430 between the refresh and the factory. (d) A shadow flag alone misses Broadcast copies. (e) +0x1C8 has sim-side clears (vfn 0x64, vfn 0x44) |
