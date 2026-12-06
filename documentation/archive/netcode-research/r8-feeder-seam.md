# R8: the comm-bypassing feeder seam

This is a static reading of the dumped NHL Legacy (Xbox 360) image. All addresses are guest addresses, and nothing was run. digest-1b (inputs) and digest-3 (tick, inputs) are taken as settled unless a finding below corrects them.

Confidence levels: **high** means read directly in the code; **medium** means inferred from code paths; **low** means a guess. "(corrected)" marks a claim the adversarial pass changed; "(added)" marks something it added. See **Verification** at the end.

## Question

Can a feeder that bypasses the comm turn the relay's per-tick slot entries into exactly the merged 0xFC records that players' copies push into the OnlineControllerUpdateQueue (OCUQ)? If it can, the stock sim, including the stock drop path, runs unchanged on a copy that holds no slot. The question has four parts:

- **(a)** the stock decoder and merge, with the Empty rule for each comm type;
- **(b)** the OCUQ record format, and how its peek runs the drop handler;
- **(c)** how strategy, lineup and controller-setting changes travel online, and when they apply;
- **(d)** the install point and preconditions of sub_8360E098 on a copy that holds no slot.

## Answer

- **Decode and merge.** Apply the comm's Empty rule per slot: in team modes, after the start gate opens, re-post the last saved wire bytes; in Versus/HUT, post nothing, so the merge waits. Decode with sub_831454F8 and sub_83145230 against a feeder-owned previous-state record. Combine the present slots in slot order with sub_831456F0 and set byte3 = 2. With two or more present slots the result is byte for byte what sub_8313EA38 pushes; with one present slot stock pushes that slot's record verbatim, padding bytes included (corrected, finding 6).
- **Push and drops.** Push only through the OCUQ's own push (sub_8313DA90). On the first tick where a slot's entry is Disconnected or missing, that slot contributes a record holding only its drop-mask bit (+0xA). The stock peek (sub_8313D9E0) then runs the stock drop handler (sub_83146CE8 → sub_831423E0). byte1 0x40 passes through unchanged.
- **Install.** Do not call sub_8360E098 yourself. StartMatch at MainGame load step 24 installs the OCUQ (0x8313E810), and the merge call site (0x83140D58) runs only after that. Replace sub_8313EA38 with the feeder's push, mute the comm receive and the local-input callback, and keep the facade and the QueueManager, which the drop handler needs. Muting the receive must still drain the NetGameDist input ring (corrected, hooks table).
- **Commands (corrected).** Lineup and GameTeam (strategy) writes go over the network as router type 2 on the 'osdk' stream in two windows: pre-match setup (with type 0 settings), and again while an online pause menu is up. The pause front end re-arms the lineup and GameTeam routing flags and resets them to 1 at resume (finding 19). Outside those windows the only channels between copies are pads, per-slot flag words and the record header. Pause-time messages apply on receipt, not at a record boundary.
- **New hazard.** sub_8313A500 marks the copy's own slot (0x83D18BF1) valid with zero flags in every record it initializes. On a copy whose slot is not a present player, every AllValidSlotsHave barrier fails (SYNCHING included) and the 0x200 frame skip stops. Build feeder records from zeroed buffers.

## Findings

### (a) Decoder and merge

1. **Entry route (high).** Each poll, the comm receive (comm vfn 0x18) posts one router message per slot through 0x8313D6C0, a synchronous dispatch to the handler at router+0x18+4×type. The router is QM+0x38; types 3, 4, 5, 6 and 0xB go to the QueueManager handler sub_8313E540 (registered at 0x83143A34-0x83143A58), which acts only on 3, 4 and 6 (added). The receive runs in the per-pass net pump (P5: sub_8314E1A0 → sub_831489F8) and again after every tick (0x828AE170).

2. **Empty rule, multi comm (high).** sub_83210B60 serves modes 3/5/7/8/9/10; entry kinds come from sub_82583288.
   - The start gate (comm+0xCC0, sub_8320EED0) opens once every active relay index has delivered any non-Empty kind since the last comm reset. StartMatch performs that reset through comm vfn 0x10 = sub_83210B10.
   - Kinds 2 and 3 are always saved per relay index: bytes at comm+0x31+0x104×i, length at comm+0x130+0x104×i.
   - After the gate opens, Empty (or kind 2/3 with length 0) re-posts the saved bytes unchanged (0x83210CE8).
   - Kinds 4 and 5 post a type-6 drop on every poll, gate open or not (0x83210CA0). Nothing else is posted while the gate is shut.

3. **Empty rule, 2-player comm (high).** sub_83210EE8 serves every other mode, including Versus (1) and HUT (6). sub_825831F0 returns ours and theirs, and both are posted with whatever length came back: ours to gd+0xA4−1, theirs to the other slot. There is no gate and no saved input. An Empty entry has length 0, and the handler ignores lengths of 1 or less, so nothing is queued and the merge waits for that player's next real input.

4. **Wire format (high).** Encoded by sub_83145378 + sub_831455E8, decoded by sub_831454F8. In order:
   - byte0: packed length (0x6C + 12 × pads sent);
   - byte1: sequence (the sender's QM+0x48, +2 per record);
   - byte2: flags in the high nibble (0x80 sync tail, 0x40 position release), the sender's slot in the low nibble;
   - u16 position mask, then u16 changed-pads mask;
   - the sender's own flag word: tag byte 0 (none) or 1 followed by a u32;
   - each changed pad: a field-mask byte, then the fields present (bit 0 buttons u16, 1 D-pad, 2-5 sticks, 6 camera yaw, 7 = delta);
   - a 12-byte sync tail if byte2 has 0x80.

   Team modes send every masked pad absolute in every record. Versus sends only changed pads, as deltas, except that a position newly in the mask is sent absolute (corrected; 0x8314543C-0x8314548C).

5. **Decode and unpack (high).**
   - **Decode.** sub_831454F8 fills the header and forces byte3 to 2 (0x83145530). It writes only the sender's own flag entry and marks it valid (sub_8360C9E0). It packs changed pads at rec+0x6C and appends the sync tail at rec+byte0.
   - **Unpack.** sub_83145230(dec, prev = QM+0x19C+slot×0xFC, out) copies all 12 flag entries, then:
     - if the sequence equals prev's, all pads repeat prev's (this is how an Empty repeat looks downstream);
     - a changed pad is decoded, and sub_8360BFA0 fills its missing fields: from prev for a delta, from defaults for an absolute pad (buttons 0x1000, yaw 0x80, others 0);
     - a masked but unchanged pad repeats prev's;
     - an unmasked position zeroes prev's pad.

     It then updates prev's pads, sequence and mask. prev starts zeroed: the QueueManager constructor and teardown memset it (0x831439CC-0x831439E0, 0x8313E500-0x8313E514).
   - **Push.** The handler queues the result only if there is room and QM+0x3C < 5 (0x8313E6DC). It ignores all inputs while QM+4 == 1 (0x8313E590).

6. **Merge, sub_8313EA38 (high).**
   - It loops while every present slot (QM+0x4C[i] ≠ −1) has a queued head (sub_8313AE78, 0x8313EAC0).
   - It copies the first present slot's record whole as the base (0x8313EC0C), then folds in each later present slot, in slot order, with sub_831456F0 (0x8313EC6C).
   - It sets byte3 to the minimum byte3, forced to 2 in team modes (0x8313EBA8, stored at 0x8313EC9C).
   - It pushes the record to *0x83C17054 (0x8313ECA0). On success it consumes byte3 frames from every head (sub_8313AEF0); a failed push ends the loop.
   - Overlapping position masks make it loop forever on the same heads (0x8313EC40).
   - After 2.5 s without a merge it raises a stall (from 0x8313ECF4: ICommUtil *0x83B6DD50 vfn 0x18(0), QM+0xD94). When QM+0xD8E is set it also schedules sub_8314E0D8 (0x8313ED6C) (added).
   - **(corrected) One present slot.** No combine runs, so the pushed record is that slot's queued record verbatim: byte4 = sender, and the padding bytes (+5, and bytes 5-7 of each flag entry) hold whatever sub_8313A500 left, which it never writes. With two or more slots sub_831456F0 zeroes its output first, so padding is 0. A byte-level shadow compare must mask padding.
   - Side effects a replacement drops (added, low impact): QM+0xD90 = time of last merge, byte 0x83C14E28 = 1 per merge (0x8313EAE0; no reader found), and the stall clear (ICommUtil vfn 0x18(1), 0x8313EB20).

7. **Combine, sub_831456F0(a, b, out) (high).** out starts zeroed, with byte0 = 0xFC.
   - Flags: all 12 entries come from a; b's own entry (slot b.byte4) is added only if b has no drop mask.
   - Masks: drop masks are OR'd; position masks must not overlap (otherwise it returns 0) and are OR'd.
   - Pads: taken by mask, from a and then from b.
   - Header: byte1 = a|b, byte2 = a's sequence, byte3 = 1 (the merge overwrites it), byte4 and +8 stay 0.

8. **Phantom valid entry (high).**
   - sub_8313A500 (record init) calls 0x8360E568, which zeroes all 12 entries and then sets valid[*0x83D18BF1] = 1 (0x8360E594-0x8360E5A8).
   - The QueueManager handler initializes both decode buffers this way (0x8313E5B0, 0x8313E5CC), as does the stock drop record (0x8313B1E4). sub_83145230 and sub_831456F0 then copy that entry through.
   - On a player's copy this does no harm: the local slot is always present, and its own entry overwrites the phantom.
   - On a copy whose 0x83D18BF1 is not a present player's slot, every merged record carries a valid entry with zero flags, so AllValidSlotsHave (0x8360DAD8) fails for 0x10 (SYNCHING), 0x100, 0x200 and 0x10000.
   - The OCUQ push itself is safe: its temporary init is overwritten by a 0xFC copy (0x8313DAC0).

### (b) The OCUQ and its drop path

9. **The OCUQ object (high).** The QueueManager constructor creates it (0x83143A20) with sub_83140BB0(400, 0x83143490): 0x18 bytes, stored at *0x83C17054, and only if that global is null (0x83140BC8) (added).
   - **Vtable 0x821673E0:** +0 destructor sub_8313D990, +4 count sub_8313A808, +8 reset sub_8313A7A8, +0xC peek sub_8313D9E0, +0x10 pop sub_8313A8B8, +0x14 push sub_8313DA90, +0x18 room check (forwarder).
   - **Fields:** +4 local-input callback (0x83143490 → sub_83142DF0), +8 active (set at StartMatch), +0xC inner CUpdateQueue of 400 records, +0x10 queued frames, +0x14 extra-frame flag.
   - The destructor reinstalls the local queue NhlLocal+0x2B0 (0x8313A760).

10. **Record format (high).**
    - **Header:** byte0 = 0xFC. byte1 = flags, the OR of all contributors (0x80 = carries sync records and is sent Guaranteed; 0x40 = position release). byte2 = sequence, which the sim never reads. byte3 = frames covered (2).
    - **Masks:** +6 position mask (read only by the 0x40 handler); +0xA drop mask (bit s = slot s dropped).
    - **Body:** +0xC holds 12 × {u32 flags, u8 valid}; +0x6C holds 12 pads by lineup position.
    - **Accounting:** push adds byte3 to +0x10 (0x8313DAF0). Pop decrements byte3 and +0x10, and removes the record when byte3 reaches 0 (0x8313A8E4-0x8313A914).

11. **Count, and the predicate earlier rounds called "pause" (high).** sub_8313A808 returns +0x10 rounded down to even and capped at 10 (0 below 2). If 0x82FEC060 is true, it adds one frame to the head record's byte3 and to +0x10 (0x8313A854-0x8313A894).

    0x82FEC060 is not a pause test. It is the current game's vfn 0x24 = sub_82FEBF68 → sub_83438878(mSimTrigger), the countdown of the first phase-0 entry, and it is true when the next fire is a B tick. digest-3 T8 holds; the "pause" reading in IN18 does not. The same predicate makes sub_8360E7D8 refresh only bit 0x1000 before B ticks (0x8360E910-0x8360E948). The real pause is MainGame sub-state 3 at game+0x2C (finding 19).

12. **The peek runs the handlers (high).**
    - sub_8313D9E0 peeks the inner queue. If the facade (*0x83C175CC, the 'OnlineGame' object, vtable 0x82168318) is null, it returns the record as is.
    - Otherwise it calls facade vfn 0x7C = sub_83146CE8(s) for each set bit s of +0xA (0x8313DA40), sub_8314B270 if byte1 & 0x40 (0x8313DA6C), and sub_8313AAD0 if (facade+0x10)+0xD8C is set. It reads +0xA without a null check (0x8313DA10), and with a facade present it reads facade+0x10 without one too (0x8313DA70) (added).
    - sub_8360E7D8 peeks at every staging: at batch start (sub_8360F170) and after each tick except a pass's last (sub_8360E988). The handlers therefore run 2-3 times per record; both are idempotent.
    - The peek comes before the flag copy and the pad walk, so a lineup change applies from its record's first tick.

13. **Stock drop path (high; the meaning of the mode table is medium).** sub_83146CE8 acts only if the facade has a QueueManager at +0x10, QM+0x4C[s] ≠ −1 and facade+8 == 1. It then calls sub_83141970(*(facade+0x18), s) and sub_831423E0(QM, s) (corrected: the first argument is the object facade+0x18 points to). sub_831423E0:
    - marks the slot gone;
    - moves the checker to the lowest present slot and, if one remains, sets the local 0x100 flag (corrected);
    - clears NHLInputSystem's valid byte for s;
    - recounts humans and asks sub_8313ABE8 whether play continues. Mode table 0x821672A0: modes 1, 2, 4 and 6 need a human on both sides; team modes need each side's minimum.

    If play continues, every lineup entry owned by s gets code −1 (sub_82C362D8). The lineup is written with its routing flag forced to 1 (0x831427E8-0x831427FC), plus GameTeam AI adjustments (0x83142800-0x83142950). sub_83513DD0, sub_8351BB48 and sub_835288C8 are not reached by direct calls (closure of 563 functions); virtual calls were not followed. With digest-3 (IN12, CPU takeover), no skater is released.

    If play does not continue, QM+0x40 = 1 (0x831429BC) stops the merge, and sub_8320F158 sets comm+0x18 = 0, which shuts the comm.

14. **Stock drop timing (medium).** After StartMatch, the handler turns the first type-6 message for a present slot into one drop record. sub_8313B1C8 builds it with byte3 2 and +0xA = 1<<s, pushes it into that slot's own queue (0x8313E764), and sets QM+0xD8C and QM+0x94[s]. Before StartMatch it only queues the drop (QM+0x88[s]), and sub_8313E798 flushes it later.

    **(corrected)** The flush (0x8313E7C0-0x8313E7E0) does not set QM+0x94[s]. Kind 5 keeps posting type 6, so the first one after StartMatch builds a second drop record for s, still before the gate opens. If the second merge runs before the first drop is applied (two packets in one receive), the second merged record also carries bit s. That depends on packet timing. The repeat is a no-op in the sim, because sub_83146CE8 sees s gone, but the bytes differ between copies.

    Once the gate is open, every active slot posts exactly one entry per tick. The drop record therefore sits at the same depth as the other slots' entries for the tick in which s first showed Disconnected or missing, and the drop bit lands in that tick's merged record on every copy. After it, s's queue is empty and s is still present, so stock merging pauses until the peek applies the drop. The content of later records is the same either way.

15. **What a feeder sets to reproduce the stock path (high).**
    - **Which record:** the record for relay tick T, the first tick where s shows kind 4 or 5. If that happens before the gate opens, use the first merged record (stock may also set the bit in the second; finding 14).
    - **What to put in it:** a zeroed contribution for s with byte3 = 2, +0xA = 1<<s, and no position bits, pads or flag entry. Fold it in with sub_831456F0 like any slot, push via sub_8313DA90, and drop s from every later record.
    - **What the copy must keep:** facade+8 == 1, facade+0x10 = the QueueManager with QM+0x4C[s] ≠ −1, and the players' lineups at gd+0x68/+0x6C.
    - Setting QM+0xD8C = 1 mirrors the stock handler, but it only affects sync checks (sub_8313AAD0 clears it and the copy's own 0x100).
    - **(added) Versus/HUT:** the 2-player comm never turns kinds 4/5 into drops. Its drops come from the link-down handler sub_83210FB8, which posts type 6 for slots 0 and 1 (0x83210FF4-0x83211020), and from the agreed disconnect sub_8313B368.

16. **byte1 0x40 (high; the "user left" meaning is medium).** Only Versus senders set it. The local builder calls sub_8313E830 when mode == 1 (0x83142E98). For a local controller whose user check fails, that function clears the position's mask bit and sets 0x40, once per controller (0x8313EA08-0x8313EA18).

    The peek's sub_8314B270 then gives code −1 to every lineup entry whose position bit is missing from the merged mask, and writes the lineup (0x8314B330). Unlike sub_831423E0, it does not force the routing flag, so the write follows the flag as it stands (corrected). A feeder gets this for free if +6 and byte1 are the OR of the contributors.

### (c) Strategy, lineup and controller settings

17. **Write path (high).** sub_82C37508(gd, team, type, buf, len) reads the signed flag byte at gd+0xC+type×0x14+team (corrected wording: tests are on flag values):
    - flag & 1 clear: the write is ignored;
    - flag & 4 set and gd+0xAC present: the write goes to the interceptor (0x82C3753C);
    - otherwise: a local copy (unless flag & 3 == 3), and for type 5 a 'GameInterfaceMsg' event (0x82C37594).

18. **The game+0xAC interceptor (high).** sub_832120B0 is installed in GameInterfaceOnline inner state 1 (0x83216B90-0x83216BFC). It:
    - stamps local lineup codes with (gd+0xA4)<<8;
    - compacts GameTeam to 0x298 bytes (sub_82C38880);
    - wraps {team, type, payload} as router message type 2;
    - queues it on the OnlineGame send list (0x83142DB0), which every net pump (P5 and after each tick) flushes through sub_83142320 → sub_83211438 → sub_8320F320 onto the 'osdk' NetGameLink stream (the relay's LobbyMessage);
    - delivers it locally to sub_832122C8 with slot −1.

    Remote copies receive the message in sub_8320F290, which posts it with slot 0. **(corrected: now traced, high)** The same state-1 code registers the GameInterfaceOnline object as the type-2 handler. 0x83216C08 calls 0x82A07670, which stores it at router+0x18+4×type. Its vtable 0x8217D32C has vfn 4 = sub_832122C8, so remote and local deliveries reach the same function. sub_832122C8 converts codes stamped with this copy's slot back to local codes and calls sub_82C38DE0. That writes the buffer, and for lineups it re-applies each entry's controller settings to ControllerSettings and NHLController (0x82C39078-0x82C391E4): scheme from +0x20, action table, flags 0x80/0x400/0x200/0x100 and +0x5C..+0x5F from +0x2C..+0x2F, and flag 0x40 and +0x60 from +0x24.

19. **Networked during setup and during online pauses (corrected; high for the writes, medium for the menu flow).**
    - Inner state 1 sets the routing flags to 7 for type 0 team 0 (gd+0xC), the lineups (gd+0x70/+0x71) and GameTeam (gd+0x84/+0x85) (0x83216C0C-0x83216C24).
    - Inner state 2 writes the lineups (sub_83215068, which also sends type-7 messages via sub_8320FD20) and the settings (sub_83216060), between ParallelSync barriers (type 8: sub_8320FA60/sub_8320FAD0, 15 s timeout).
    - Inner state 3 sets all five flags back to 1 (0x83216A10-0x83216A2C). The terminal setup step sub_83212B30, run for setup states 8 and 9, does the same (0x83212B58-0x83212B68).
    - Setup completion is what gives the facade its QueueManager (0x8314BC28-0x8314BC40), and StartMatch needs that, so the reset happens before the OCUQ install.
    - **(corrected) The earlier claim that nothing re-arms the flags during play is false.** A scan for gd-based writes finds the online pause front end, which runs per frame from sub_829F1EA0 (a pause-menu class method, vtable entry 0x8204DB68).
      - On entering a pause, sub_829F1318 runs when game+0x2C == 3 and no valid slot carries 4. Online, it calls sub_829EF410 (0x829F1548-0x829F1568).
      - sub_829EF410 sets gd+0x70/+0x71/+0x84/+0x85 (not gd+0xC) to 7 in online Versus/HUT, or to 5 or 2 in team modes depending on (FE+4)+0xB4 (0x829EF44C-0x829EF498).
      - With 7 or 5, pause-menu lineup and strategy writes go to the interceptor and onto 'osdk'. With 2, the copy's own writes are ignored, and sub_82C38DE0 still applies remote ones, because it accepts flag & 2.
      - At resume, the exit phases sub_829EF0F8, sub_829EFD30 and sub_829F01D0 pump sub_831423A0 200 times and then set the flags back to 1 (0x829EF338-0x829EF370; sub_829F01D0 resets only +0x84/+0x85).
      - sub_82E268C0 enters sub-state 3 only from sub-states 1, 2 and 5, saving the previous one at game+0x34.
    - Supporting evidence: sub_8289FF38 writes GameTeam and GameStats through sub_82C37508 on every tick while game+0x2C is not 0 or 3 (0x828A00A0, 0x828A00BC). With flags at 7 that would broadcast twice a tick, which is why the pause code re-arms routing only while the copy-out is suspended.

20. **When each kind of change applies (corrected; medium).**
    - **Setup messages** apply on receipt, in P5, in the in-loop netcode call (0x828AE170) or inside setup's own blocking ParallelSync waits. All of this happens before StartMatch, so before the first merged record.
    - **Drop and 0x40 lineup writes** apply in the OCUQ peek, before their record's first tick, on the same record on every copy.
    - **Pads and flag words** apply in sub_8360E7D8 before each tick; full pads only before A ticks.
    - **Pause-menu writes (corrected).** During an online pause, lineup and GameTeam edits are networked and apply on receipt, in whichever pump runs: P5, after a tick, or the 200-pump flush at resume. They are not tied to a record.
      - Lineup changes reach the pad walk at the next staging.
      - GameTeam changes reach the sim at the first tick after resume, when the copy-out restarts.
      - Parity needs every message to arrive before the resume record (open question 6).
    - **Other UI writes made during play** stay local and run whenever the FE runs (P8, or the FEUpdate job alongside AiModule0/1). They include lineups (sub_829FC5E8), a leaving controller's entry (sub_829AE240 event 0x70), controller settings (sub_829FEBF8, sub_829FA000, sub_829F41B8) and the strategy and lineup natives (0x826F0650 and 0x826F0770 → *0x83D941BC vfn 8/0x10; their implementations were not traced). ControllerSettings writes are never routed.
    - **In-game menu choices** travel as the sender's flag bits: sub_829AE240 sets or clears 4, 0x40 and 0x80 (0x829AE604-0x829AE7B4). The pause entry is agreed the same way: all valid slots carrying 1, 2 or 0x800000 request sub-state 3 (sub_829F1318).

### (d) Install point and preconditions on a copy with no slot

21. **Stock install chain (high).**
    1. MainGame load step 24 (step table 0x82013EF0, case 0x828AD2A4) calls sub_8289FCB8.
    2. If game+0x48 is 0, 1, 2 or 5 (added, 0x8289FCF0-0x8289FD1C) and INHLOnlineState vfn 0x18 (the online byte at OnlineState+4) is true, that calls ICommUtil vfn 0x18(0) and then StartMatch sub_83146BD8 through the OnlineGame service pointer *0x83B6DCFC, vfn 0x54 (0x8289FD60).
    3. StartMatch first calls sub_83141888(*(facade+0x18)) (added). If facade+0x10 is set, it then runs sub_8313E798. That function flushes queued drops, sets QM+0xD70 = 0 and OCUQ+8 = 1, calls sub_8360E098(*0x83D18BE8, *0x83C17054) at 0x8313E810, and sets the render lag parameters (sub_8313AE00).
    4. StartMatch then resets the comm (0x8313AB88 → comm vfn 0x10).

    Load steps run inside due ticks (sub_828ADFD8 → sub_82FEC758 → sub_8289FF38 → vfn 0x34).

22. **What the swap does (high).**
    - sub_8360E098 stores the queue at NHLInputSystem+0x10 and resets it (vfn 8 clears the inner queue and +0x10), so anything pushed before the swap is lost.
    - It zeroes the 12 flag words but not the valid bytes, and zeroes +0xC and +0x84.
    - Because +0xC drops to 0 mid-pass, the rest of that pass still ticks the game (more load steps) but stages no input.
    - From then on, the OCUQ count alone sets the number of ticks per pass, so load steps 25-28 advance only as merged records arrive.
    - The merge call site 0x83140D58 returns while QM+0xD70 ≠ 0 or QM+0x40 ≠ 0. A feeder placed there therefore cannot push before the install.

23. **Preconditions.**
    - **Setup completed (high).** facade+4 = 0, facade+8 = 1, and facade+0x10 = the QueueManager built in setup state 1 (0x832147A8). A member missing from the '@'-filtered gsmp list fails setup (state 9) and gets no QueueManager, so a copy with no slot needs the plan's preset index.
    - **Online byte (high).** INHLOnlineState's online byte must be true at load step 24, or StartMatch is skipped.
    - **Slot list (high).** QM+0x44 and QM+0x4C[] must list the players' slots (the drop handler needs them). The copy's own index must not be a present slot that nothing ever fills.
    - **Local slot index (high).** 0x83D18BF1 must be below 12, because the record init uses it as an index without checking. Feeder records must not use sub_8313A500 (finding 8).
    - **Aliasing (medium).** Setting the index to a present player's slot also removes the phantom entry. But it makes sub_832122C8 turn that player's lineup codes into local codes on this copy, which exposes those controllers' real-time slot to local pads.
    - **No other OCUQ producer (high).** Turn off the stock merge and the local builder. The local builder pushes its own record straight into the OCUQ when QM+0x40 is set (0x83142F78-0x83142F98).

24. **Unguarded service dereferences (high).** All exist on a normally booted copy; they matter only for a stripped server build. App init sub_828B0720 creates all three services (0x828B0AE8, 0x828B084C, 0x828B1670).
    - **INhlAISavedInputs (*0x83B6DD1C).** sub_8360E7D8 calls its vfn 0x30 and 0x34 whenever +0xC ≠ 0 (0x8360E7FC, 0x8360E80C), and vfn 0x38 for each applied position (0x8360E900). In retail all three are an empty blr (vtable 0x82014548).
    - **NHLCommAPIInterface (*0x83B6DC7C).** For each applied position, sub_8360E7D8 also calls its vfn 0x24 = 0x83145F78, which loads *0x83C17050 (OnlineState) without a null check and calls that object's vfn 0x18 (0x8360E94C).
    - **INHLOnlineState (*0x83B6DD60).** sub_828A0360 calls its vfn 0x40 on every tick once a game exists (0x828A0398).

25. **Local flag block NhlLocal+0x1C0 (high).** It is the flag block of the local record at NhlLocal+0x1B4; the valid bytes are at +0x1C4+8s, initialized at 0x8360F30C. The sim and FE write only entry [0x83D18BF1], and only while that entry's valid byte is set (sub_8360D630, 0x8360D64C).

    The block reaches merged records only through the local builders: online sub_83142DF0, and offline sub_8360FCD8/sub_8360FBF8, whose pushes go only to NhlLocal+0x2B0. With the local-input callback suppressed, the slotless copy's own requests (SYNCHING 0x10/0x200, menu bits) never reach its sim; the players' flags arrive in the feeder's records instead.

    **(added)** sub_83142DF0 also owns two match-level switches, which the suppression removes on the slotless copy:
    - the agreed disconnect: AllValidSlotsHave(0x10000) → sub_8313B368;
    - the end-of-match switch: facade vfn 0x20 (facade+0xCC == 9, sub_83149130) → QM+0x40 = 1, comm shut, then direct OCUQ pushes (0x83142EF4-0x83142F98).

26. **A copy with no facade (high).** If *0x83C175CC is null, an OCUQ built with sub_83140BB0(400, 0) and installed with sub_8360E098 paces ticks correctly. But the peek then passes records through untouched: no drop handler and no 0x40 release. Drop parity therefore needs a real facade and QueueManager.

## Hooks for the probe build

Run the probe in two stages:

- **Shadow, on a player's copy.** Nothing changes. The probe compares the feeder's record k byte for byte with the k-th record the stock merge pushes (mask padding; finding 6).
- **Takeover, on the copy with no slot.** The feeder replaces the merge.

Wrap guest functions the way src/online/sync_vote.cpp does (REX_FUNC plus __imp__).

| Function | Address | Stage | Purpose |
|---|---|---|---|
| Multi comm receive | sub_83210B60 (comm vfn 0x18) | Shadow: capture. Takeover: drain, post nothing (corrected) | Captures each polled entry (relay index, kind, length, bytes) and the gate byte comm+0xCC0 as feeder input. In takeover it must still call sub_82583288 and discard the result: sub_825844A0 stops reading input packets once its 64-entry ring is full (0x825844CC-0x82584504), and only the query drains it. The effect of a stalled ring on the link, the 'osdk' stream and the relay is unverified. |
| 2-player comm receive | sub_83210EE8 | Same as above | Same, for Versus/HUT: ours, theirs and their lengths; drain with sub_825831F0. |
| QueueManager merge | sub_8313EA38 (only caller: the tail branch at 0x83140D70, from 0x83140D58) | Shadow: call original. Takeover: replace | Takeover: pushes each finished feeder record through OCUQ vfn 0x14 until it returns 0. Same pass position (P5) as stock, with no slot queues and no stall timer. |
| OCUQ push | sub_8313DA90 | Both: log | Logs every record and its caller: the merge (0x8313ECAC) or the local direct push (0x83142F98). In shadow, compares it with the feeder's record. |
| Local-input callback driver | sub_8313A930 (sole caller 0x83145AE4 in sub_83145AA0, which runs at 0x8314E1C4 in P5 and 0x828AE178 after each tick) (corrected) | Takeover: return | Stops the slotless copy building, sending or directly pushing its own input (sub_83142DF0). Also removes the agreed disconnect and end-of-match switch (finding 25). |
| StartMatch prep | sub_8313E798 (swap at 0x8313E810) | Both: log, then reset the feeder | Marks the install. Feeder state (record index, 12 previous-state records, saved entries, gate) starts here. |
| OCUQ peek | sub_8313D9E0 | Both: log | Logs the record index, drop mask and byte1 at each staging, to check that the drop and 0x40 handlers run on the same record as on players. |
| Drop record | sub_8313B1C8 | Shadow: log | Logs the slot and its queue depth, to check finding 14 (including the second record). |
| Slot removal | sub_831423E0 | Both: log | Logs the slot, record index, sub_8313ABE8 result and lineup writes. |
| Position release | sub_8314B270 | Both: log | Logs 0x40 events and the codes set to −1. |
| Pad apply | sub_8360E7D8 | Both: log | Logs a hash of NHLInputSystem+0x14..+0x73 and the 12 staged pads per call, for comparison across copies. |
| Networked writes (added) | sub_832120B0 (send), sub_832122C8 (apply), sub_829EF410 (pause re-arm) | Both: log | Logs team, type, length and slot of every routed GameInterface write, and the record index current at receipt, to check finding 19-20 parity. |

The feeder itself calls sub_831454F8, sub_83145230 and sub_831456F0 on guest buffers it owns, which start zeroed. It never uses sub_8313A500 or sub_8313B1C8, and it needs no hook on sub_8360E098.

## Open questions for runtime experiments

1. **Byte equality.** Over full team and Versus matches, does feeder record k equal stock merged record k byte for byte, including Empty repeats, the gate opening and catch-up ticks? Expected benign differences: padding with one present slot, and a repeated drop bit after a pre-StartMatch drop (findings 6, 14).
2. **Hook routing.** Does the tail branch at 0x83140D70 go through a REX_FUNC override of sub_8313EA38?
3. **Drop timing (finding 14).** On every player's copy, which record index carries the drop bit and runs sub_831423E0?
4. **Phantom entry (finding 8).** On a slotless copy whose index is not a player's, does SYNCHING hang with stock-initialized records and clear with zeroed ones?
5. **Play-start alignment.** At which record index does each copy (players and the feeder) reach lifecycle 2, its first mSimTrigger fire and its first SYNCHING exit, and what A/B phase does it hold there?
6. **Pause edits (corrected).** Statically, pause-menu lineup and GameTeam writes are networked (finding 19). At runtime: do they all arrive before the resume record on every copy, does the slotless copy receive and apply them, and do lineup changes applied mid-pause at different ticks leave controller state (previous pad, heading) different at resume?
7. **In-play stream traffic.** Which router message types arrive on the 'osdk' stream after StartMatch (sub_8320F290)? Type 2 is expected during online pauses; the senders of types 0 and 0xA were not traced.
8. **QueueManager gates.** What values do QM+4 and QM+0x3C hold during play on players' copies? They gate pushes (finding 5).
9. **Match end.** Once a drop ends the match (QM+0x40 = 1, comm+0x18 = 0), or the facade reaches state 9, players' copies push their own records directly (finding 25). What keeps each copy ticking then, and what should the feeder push?
10. **Agreed disconnect.** When all valid slots carry 0x10000 (sub_8313B368), which record index carries the resulting drops on each copy?
11. **Undrained ring (added).** If a takeover copy stops draining NetGameDist, does the link stop acknowledging, and does the relay drop or stall it?

## Assumptions

- This is a static reading of a title-screen dump. Runtime values (QM+4, QM+0x3C, the routing flag bytes, setup timing) are inferred from code paths.
- The relay's tick log gives, for every tick, each slot's entry kind and bytes in the order each player's comm sees them. A slot's relay index maps to its gsmp game index as it does on players' copies.
- The copy with no slot goes through stock online setup with the plan's preset index, so it has a facade, a QueueManager, an OCUQ and the players' lineups.
- sub_83141970 (*(facade+0x18), in the drop path) is session bookkeeping with no effect on the sim. This was not traced.
- 'ICommUtil' for the service at 0x83B6DD50 comes from its registration name string. What its vfn 0x18 does is unverified.
- That game+0x2C == 3 is the in-game pause comes from its entry and exit rules and the Pause::* front-end classes around vtable 0x8204DB54; the menu flow itself was not traced screen by screen.

## Verification

Adversarial re-check against the image with the helper. Each row covers one finding (or the named section).

| Claim | Verdict | Evidence |
|---|---|---|
| 1 | CONFIRMED | 0x8313D6C0 dispatches to router+0x18+4×type; QM ctor stores QM at router+0x24/0x28/0x2C/0x30/0x44; handler acts on 3/4/6 only |
| 2 | CONFIRMED | sub_83210B60 saves at 0x83210CCC, re-posts at 0x83210CE8, type 6 at 0x83210CA0; sub_8320EED0 latches non-1 kinds; sub_83210B10 clears latches and cc0 |
| 3 | CONFIRMED | sub_83210EE8 posts type 3 to gd+0xA4−1 and 1−that, two queries per poll, no gate |
| 4 | CORRECTED | sub_83145378 sends absolute when the team flag is set or the position was not in prev's mask (0x8314543C) |
| 5 | CONFIRMED | decode forces byte3 at 0x83145530; unpack branches at 0x83145298/0x831452E4/0x83145328; sub_8360BFA0 defaults 0x1000/0x80 |
| 6 | CORRECTED | merge flow verified; single-slot case pushes the queued record whole (0x8313EC0C then straight to 0x8313EC90); stall also calls sub_8314E0D8 |
| 7 | CONFIRMED | sub_831456F0: memset, 0x8360C928 copy, own entry only if +0xA is 0, overlap returns 0, byte3 = 1 |
| 8 | CONFIRMED | 0x8360E568 sets valid[*0x83D18BF1]; handler inits at 0x8313E5B0/0x8313E5CC; AllValidSlotsHave fails on any valid zero entry |
| 9 | CONFIRMED | vtable 0x821673E0 entries match; ctor sub_8313D910 fields match; creation skipped if *0x83C17054 is set |
| 10 | CONFIRMED | push adds temp byte3 (0x8313DAF0); pop at 0x8313A8E4-0x8313A914 |
| 11 | CONFIRMED | sub_8313A808 even/cap/extra frame; 0x82FEC060 → vfn 0x24 → sub_83438878, as digest-3 T8 |
| 12 | CONFIRMED | sub_8313D9E0 calls facade vfn 0x7C per bit, sub_8314B270 on 0x40, sub_8313AAD0 on QM+0xD8C; facade+0x10 also unchecked |
| 13 | CORRECTED | arg is *(facade+0x18) (0x83146D44); 0x100 set only when a present slot remains (0x83142494-0x831424B0); no direct call path to release functions |
| 14 | CORRECTED | flush at 0x8313E7C0-0x8313E7E0 never sets QM+0x94[s]; handler 0x8313E750 then builds a second drop record |
| 15 | CORRECTED | field list confirmed; Versus drops come from sub_83210FB8 (slots 0 and 1) and sub_8313B368, never from kinds 4/5 |
| 16 | CORRECTED | sub_8313E830 confirmed; sub_8314B270 writes at 0x8314B330 without forcing the routing flag |
| 17 | CORRECTED | wording only: tests are flag & 1 (0x82C37534), flag & 4 (0x82C37548), flag & 3 == 3 (0x82C3756C) |
| 18 | CONFIRMED | upgraded to high: type-2 handler registered at 0x83216C08 via 0x82A07670; vfn 4 of vtable 0x8217D32C is sub_832122C8 |
| 19 | CORRECTED | sub_829EF410 sets routing flags to 7/5/2 during an online pause (0x829EF488-0x829EF498); sub_829EF0F8 resets them after 200 pumps |
| 20 | CORRECTED | pause-time routed writes apply on receipt; copy-out suspended while game+0x2C is 3 (sub_8289FF38) |
| 21 | CORRECTED | chain confirmed; extra game+0x48 test (0x8289FCF0); StartMatch called via *0x83B6DCFC; sub_83141888 first |
| 22 | CONFIRMED | sub_8360E098 body; tick loop caches +0xC in r24 (0x828AE118); sub_8360E988 returns while +0xC is 0 |
| 23 | CONFIRMED | facade fields at 0x8314BC30-0x8314BC40; QM built at 0x832147A8 into setup+0xB4; slot index unchecked in 0x8360E568 |
| 24 | CONFIRMED | getters 0x8289F4F0/0x8289F270/0x8289F5D0; vtable 0x82014548 slots 0x30-0x38 are blr; creation sites as cited |
| 25 | CONFIRMED | sub_8360D630 checks valid at +4; init at 0x8360F30C; builder end-of-match and agreed-disconnect paths added |
| 26 | CONFIRMED | peek returns early when *0x83C175CC is null (0x8313DA0C) |
| Answer: Commands | CORRECTED | follows 19 |
| Hooks: comm receive | CORRECTED | NetGameDist ring-full check at 0x825844CC-0x82584504 |
| Hooks: local-input driver | CORRECTED | callers of sub_8313A930: only 0x83145AE4 |
| Assumption: type-2 handler | REMOVED | traced (row 18) |
