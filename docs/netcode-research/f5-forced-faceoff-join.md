# F5: forcing a drifted, early, frozen or joining copy into a faceoff at the barrier-exit record

Static reading of the dumped NHL Legacy (Xbox 360) image; nothing was run. Addresses are guest addresses and `sub_X` is a guest function. Each claim carries a confidence (high / medium / low). This note builds on f1-f2-d10-faceoff.md, f3-c1-faceoff-rederive.md (verified since this note was drafted; its corrected claims are used below), r8-feeder-seam.md, a8-camera-gating.md, s2-a3-spectator-frames.md, digest-1a and digest-3.

Terms: `S` = SitcomData 0x83C1D220 (state +0, age +0x1C). `G` = `*0x83C1E89C`; `mgr` = `*(G+0x174)`; `AD` = 0x83C87508; `game` = `*0x83BFE998` (sub-state +0x2C, requested +0x30, resume +0x38); `SM` = ScriptsManager `*(G+0x17C)`. SITCOM states (table 0x83AA5B20, 16 B per state: enter, update, exit, name): 0 PRE_GAME, 1 PRE_FACEOFF, 2 SYNCHING, 3 FACEOFF, 4 GAME_ON, 5 GOOF_OFF, 6 PREFIGHT, 7 FIGHT, 8 POSTFIGHT, 9 DONE, 0xA STORYTELLER, 0xB NISVIEWER. X = the barrier-exit record; R = the restore record (X+1, or X+2 under the team-mode frame skip); E = the referee's SYNCHING entry record. "Index" = records consumed (pop in sub_8360E988). "Marked copy" = a copy the referee has told is out of the flow for this faceoff.

## Question

F5: can a copy that is still in live play when everyone else reached the whistle, or that stopped early, or that was frozen, be put into the faceoff at the players' barrier-exit record, load the referee's milestone (and decode bases), and continue in step? Which SITCOM transitions and writes force it from GAME_ON, GOOF_OFF, STORYTELLER, PRE_FACEOFF and FIGHT? What scene, presentation and camera state must be reset so it does not wait on a script? What do the input layer and the feeder need? What stays wrong afterwards? Is a mid-match spectator join at a faceoff feasible with the same mechanism?

## Answer

- Feasible for drifted and early copies with host code only (medium); for frozen copies and mid-match spectators only after A3 and a setup snapshot (low-medium). The game already jumps from live play to a faceoff (the 2-player rewind calls SITCOM_Resynch from GAME_ON), and the restore rewrites the SITCOM state itself. (corrected) C1 must also carry the 16-byte FightMachine and the sync-record counter, and a headless referee must run the period-end intermission callback itself (findings 6, 11, 23).
- Do not force SYNCHING early. (corrected) On X's A tick, set AD+0xC9 = 1 when the milestone driver returns, which is before the clock. Then, at the SITCOM driver: flush scripts if busy (sub_834D51B8, then a second script end as the rematch does), reset the FightMachine only if the copy is in a fight state, clear the take and sync-recording bytes, and call the setter with SYNCHING. Its update sees X's all-slot 0x10 and runs the stock exit, so everything from SYNCHING exit on matches in-step copies.
- A marked player copy raises its own 0x10|0x200 from host code (else X never comes) and holds before any all-0x10 record until the referee names X. Slotless copies exit SYNCHING only at X; (added) so must a marked player copy that is already in SYNCHING.
- C1 must also carry SitcomData 0x00-0x47 (only 9 bytes are in the milestone) and TS+0x148. Frozen or joining copies pop skipped records through the OCUQ peek, replay their pads into the controllers, advance the frame-skip counter and resume on an A tick; decode bases are needed only by a feeder that decodes raw relay entries.
- Still per copy after R: stale slot indices, event history older than the take, PlayerAI and LineChangeHUD leftovers, director target, UIN outputs of X's tick, and (added) a possible missing sync record between X and R. Spectator joins inherit all of these at full strength.

## Findings

### A. The SITCOM machinery

1. **Setter and driver.** The setter sub_8330C890(s) runs the old state's exit (0x8330C8CC), stores s (0x8330C8D4), runs s's enter (0x8330C8EC), zeroes the age (0x8330C8FC) and runs the update of whatever state is current after the enter (0x8330C914). The driver sub_8330C830 runs the current update, then increments the age (0x8330C878). AI0 calls the driver only in game sub-states 0, 1 and 2 (0x8340A9BC, 0x8340A978, 0x8340A7D8), each time after the milestone driver; in sub-state 3 it runs only sub_834D52F8 (0x8340A7A8), in 4 the rematch path, in 5 nothing. High.
2. **The barrier exit.** SYNCHING update sub_8330D2C8 ORs its own 0x10 (0x8330D2F0), tests AllValidSlotsHave(0x10) on the staged flags (0x8330D300), and on success clears its 0x10 (0x8330D314) and calls SITCOM_Resynch sub_8330C920 (0x8330D324). Otherwise, online, it calls sub_834D4D28, which starts the waiting script 0x45 when no script is busy (0x834D4DB4, 0x834D4DD0), and bails to STORYTELLER if S+0x38 is set (0x8330D364). SITCOM_Resynch calls CommAPI vfn 0x78 when online (0x8330C960), asks the running NIS to skip (sub_834CCF50, 0x8330C974) and calls the setter with FACEOFF (0x8330C97C). High.
3. **SYNCHING exit and FACEOFF enter, the work an X transition must include.** SYNCHING exit sub_8330D470 clears its own 0x200 (0x8330D4A0). (corrected) The rest runs online only; offline it branches to the epilogue (0x8330D4BC). With S+0x38 == 0 it asks the script to skip and runs one ScriptsManager update (0x8330D4E4, 0x8330D4EC). Then it calls ICommUtil vfn 0x18(1) (0x8330D504; r8 saw this call clear the stall state) and clears S+0x24 bit 0x01000000, the presentation-ready latch (0x8330D50C). FACEOFF enter sub_8331E8A8 sets its own 0x80000|0x100000 (0x8331E8C8, 0x8331E8D4), zeroes 0x83CC41F4..+0xC (0x8331E8EC), increments the faceoff counters S+0x44/+0x40 (0x8331E90C, 0x8331E910), requests the restore (0x8331E914), writes game+0x3C = 0 and game+0x30 = game+0x38 (0x8331E930-0x8331E938), and resets the replay stream (0x8331EA88). High.
4. **The game already forces a faceoff from live play.** The 2-player rewind UIN_CheckForResync sub_835128C0 calls SITCOM_Resynch at 0x83512970. It does so when any valid slot's staged flags show 0x8 and CommAPI vfn 0x48 is false (0x8351293C-0x83512960), behind an edge latch (0x83CC75C8). It runs from AI1's gameplay update (0x83402D8C, right after UIN at 0x83402D88). (corrected) It tests no SITCOM state. sub_83408308 runs that update in sub-states other than 0, 2 and 3 (0x83408328-0x83408348), so in live play it fires from GAME_ON. The restore then rewrites the state with a raw store of FACEOFF and age 0, no exit or enter (SynchFrameData 0x83410E44 → 0x8330CB70). So GAME_ON → FACEOFF → restore is a shipped path. High (code); medium that nothing stoppage-only is missing, since live rewinds restored agreement until the next lag event (digest-1a C3).
5. **Only 9 bytes of S are in the milestone:** +0, +0xC (whistle reason) and +0x16 (GOOF_OFF skip flag). The serializer takes its descriptor from S+0x48 (0x8330C7CC) (digest-1a; the descriptor is built at runtime and was not re-derived here).
   - (corrected) The whistle handler sub_83326280 rewrites +0xC..+0x1A at every whistle (0x833262D4-0x83326304) and +0x34 in normal games (0x83326424). It writes +0x3C, +0x40 and +0x44 only on some paths: +0x3C for reason 1 (0x83326530), +0x44 for reason 1 and one overtime case (0x83326548), and all three on the warm-up exit (0x83326690-0x83326694). A copy that missed the whistle keeps its previous stoppage's values.
   - (corrected) Readers: the period phase +0x34 is read through the getter 0x8330C998 at about 50 call sites, including gameplay code (sub_833D9578, the fight update sub_833DEF68, sub_83506908, the restore sub_8341C8C8). Other readers are the whistle handler, STORYTELLER and FE code that writes game+0x30 (sub_829A7328, store at 0x829A77D4). Besides FACEOFF enter, +0x40 is read only by replay code (sub_8335AEF0, sub_8335B048, sub_8335CC60, through 0x8330D868).
   - A field scan finds no heap pointer in 0x00-0x47; +0x28/+0x2C hold sign-extended team and player bytes (0x833DD2F4-0x833DD308).

   High for the writers; medium that nothing in 0x00-0x47 is per-copy by nature.
6. **Who defines X.** Only the referee's own exit is authoritative (its sub_8330C920 call with LR 0x8330D328). The players' flags alone are ambiguous: the GOOF_OFF skip barrier also uses 0x10 (0x83326F50, cleared at 0x83326FA8), and after a skip a copy can pass STORYTELLER, PRE_FACEOFF and SYNCHING inside one A tick (finding 1) and exit on that same barrier record without 0x200 showing. The referee holds no slot, so a late referee would miss X. (corrected) It must enter SYNCHING no later than the last player; "by the GOOF_OFF-end record" is not achievable in general, because STORYTELLER sub_83328930 also waits on things the latch does not cover:
   - Readiness needs a ScriptsManager in both STORYTELLER and PRE_FACEOFF (0x833289CC, 0x8330D288). It then needs sub_834D52F8, which is true when the scripts are idle, on a skip, on a pause request, or with S+0x24 bit 0x01000000 (read through 0x8330CB20 at 0x834D5348). Host code sets that bit after STORYTELLER enter and PRE_FACEOFF enter, as the plan's presentation skip intends.
   - Online, STORYTELLER then waits while any valid slot shows 0x1, 0x2 or 0x800000 (0x83328B08-0x83328B54; stream-driven, so common to all copies), while the sub-state or request is 3 (0x83328B60-0x83328B80), and while the sim-driven line swap sub_8338F6B0 fires (0x83328BE0).
   - (added) At a period end (S+0xC == 1 with S+0x3C == 1) it hands sub_8330D1E0 to the FE interface `*0x83B6DD10` (vfn 0x28, 0x83328AC4-0x83328ADC), sets S+0x3C = 2 and parks (0x83328A2C-0x83328A54). It stays parked until that callback flushes scripts and sets S+0x3C = 3 (0x8330D20C). Only FE code sets the interface (0x829B0630); without it the copy parks forever. A headless referee must therefore call sub_8330D1E0 itself.
   - (added) A referee that runs ahead can exit early too. If it enters SYNCHING inside the stale tail of a GOOF_OFF skip barrier (records after the barrier that still show everyone's 0x10), it exits there, while parked players exit later. Outside the period-end park every hold is shared, and a skip sets S+0x16 on every copy, so all copies chain alike. The referee should call sub_8330D1E0 only after it has consumed a record without all-valid 0x10 since the barrier.

   Medium (code); low-medium that no other per-copy hold exists.

### B. The forced transition at X, per starting state

7. **Do not enter SYNCHING early.** A copy forced into SYNCHING during live play still has its clock running (AD+0xC9 = 0). AI1's rules can then whistle, and the whistle path sub_83481038 → sub_83326280 clears the copy's own 0x10 (0x8332630C) and leaves SYNCHING through the setter. Forcing at X avoids this, and so does a host-raised 0x10 (finding 14). Medium (no rule was shown to whistle in SYNCHING; the exposure is the clock-running test 0x8346F6B8 that rules use, for example 0x83504840).
8. **The sequence on X's A tick** (on a marked copy, index == X; step 1 at the milestone driver, steps 2-6 at sub_8330C830 entry):
   1. (corrected) AD+0xC9 = 1 (as 0x8346F6A0 does) when the milestone driver returns (0x8340A8B0 in sub-state 1). That is before the clock (0x8340A8F0), the 0:00 whistle (0x8340A960) and the officials and fight updates (0x8340A964, 0x8340A970), which all run before the SITCOM driver (0x8340A978), so a hook at the SITCOM driver cannot stop them on X. After the SITCOM driver the flag also stops the whistle detection (sub_83488E48 returns at once while 0x833FB660 is true, 0x83488E54-0x83488E60), AI1's clock-gated rules and AI1's cut-in kill (a8 finding 4). Each then behaves as on in-step copies.
   2. If SM is busy (+0x3EC or +0x568 bit 0x80), or game+0x2C == 2, or SM+0x57A != 0: sub_834D51B8(SM), (corrected) then sub_834D2630(SM, 0), as the rematch does (0x8341CC3C, 0x8341CC48; finding 10).
   3. (corrected) sub_833D8FF8 (FightMachine reset) only if the copy is in PREFIGHT, FIGHT or POSTFIGHT, so that its own fighters are released. In-step copies do not reliably hold a reset machine (finding 11), so the machine's contents at R come from C1.
   4. Byte 0x83C60F00 = 0 (no take may run at R: the driver takes before it restores, 0x8337D724/0x8337D750), and `**0x83AE83B4` = 0 (sync recording off, as TakeMilestone does at 0x83410D28; SynchFrameData turns it on at 0x834110C8). (corrected) This matches in-step copies only when the referee's take ran before X. In the skip chain (X = the GOOF_OFF-end record, finding 6) the referee and in-step copies still have the take pending at R, and they record through X. The forced copy cannot record correctly before R (its game time is its own until the restore), so it then owes one sync record (finding 23).
   5. If S+0 != 2: call sub_8330C890(2) and then S+0x1C += 1, instead of the original driver. Its SYNCHING enter writes own 0x200, 0x83CC5401 = 0 and S+0x38 = 0 (0x8330D018-0x8330D034); its SYNCHING update finds X's all-slot 0x10 and runs finding 2's exit. If S+0 == 2: call the original driver.
   6. If the staged flags do not show 0x10 in every valid slot, abort and report: the copy's stream differs. Precondition: game+0x2C ∈ {0, 1, 2} at X, otherwise the driver never runs (finding 1) and the force fails.

   From SYNCHING exit on, the code path is the in-step one, the restore is requested on X, and the FACEOFF age is 1 after the driver either way. High (code).
9. **What each starting state's exit adds** (table word 0x83AA5B28 + 16·s):

| From | Exit run by the setter | Notes |
|---|---|---|
| GAME_ON (4) | none (0x833FBEA0 is a bare blr) | Skips the whole stoppage flow; finding 21 lists what that leaves |
| GOOF_OFF (5) | sub_8331EDB8 | S+0x20 = −1, AD+0x1B8 = 0 unless reason 4, per-team sub_834141F8, zeroes 10 words at *(G+0x18C), posts GoofOffIsOver; the same work in-step copies did at their GOOF_OFF end. (added) Also sub_8331B508 at a 0:00 clock, sub_834FB398 on players and referee, and puck 0x834EC5B0 |
| STORYTELLER (0xA) | sub_83315EB8 | Net reset sub_83315E78 (the restore's object reset also covers the nets, f3 finding 2), clears own 0x200 |
| PRE_FACEOFF (1) | 0x8330D460 | Clears own 0x200 |
| SYNCHING (2) | not called | Slotless and (corrected) marked copies: exit suppressed until X (findings 13, 14) |
| PREFIGHT (6), FIGHT (7) | none | FightMachine reset is step 3 |
| POSTFIGHT (8) | 0x8331F090 | S+0x20 = −1, then sub_83319E30 |
| NISVIEWER (0xB) | 0x833163C8 | Net reset |
| FACEOFF (3), after an early restore of its own | sub_8331ED28 | Overlay event only; the forced restore at R replaces the early one |
| PRE_GAME (0), a joining copy | 0x8330D420 | Shootout or warm-up set-up (sub_833C2170) only when 0x833FB840 or 0x833FBB58 holds |
| DONE (9) | — | Cannot be recovered: the copy has ended the game |

   High for the exits; medium that their side effects either land inside the milestone or are presentation.

### C. Scripts, sub-state and cameras

10. **Sub-state and scripts.**
    - A script start sets game+0x30 = 2 and SM+0x57A = 1 (sub_834D1678, 0x834D16F0/0x834D16F4), (added) only when a pending script exists (SM+0xDC).
    - Each ScriptsManager update keeps requesting 2 while +0x57A is set and the sub-state is below 2, and requests the resume once +0x57B is set in sub-state 2 (0x834D3148-0x834D318C). (added) In sub-state 2 it also clears +0x57A, and below 2 it clears +0x57B.
    - A script end clears +0x57A (0x834D27C4). (corrected) It writes game+0x30 = game+0x38 and +0x57B = 1 (0x834D288C, 0x834D2890) only when SM+0x3EC bit 0x10 is clear and SM+0x578 is 0 (0x834D2860-0x834D2874). SM+0x578 is only ever stored as 0 (constructor sub_834D1F98 at 0x834D2058, script start at 0x834D16CC), so bit 0x10 is the real gate.
    - The latch sub_82E268C0 applies +0x30 at each A tick's start (0x82E2693C) and enters 3 (pause) only from 1, 2 or 5. FACEOFF enter writes +0x30 = +0x38 on every copy at X, so the sub-state converges to the resume value (1) at R. (corrected) The exception is a copy whose script is still marked running (+0x57A) at X's B tick: that tick's ScriptsManager update re-requests 2 after FACEOFF enter's write (0x834D3170-0x834D318C). This hazard belongs to in-step copies too, so compare game+0x2C at R with the referee's.
    - sub_834D51B8 is the game's own flush: skip request, 20 forced updates, script end (0x834D51D0, 0x834D51E8, 0x834D51FC). The game also calls it from sub_834D52F8 when a pause is requested (0x834D5460). (corrected) It sets SM+0x3EC bit 0x10 first (0x834D51DC), so its own script end skips the resume write and +0x57B. The rematch reset therefore ends the script a second time after the flush (0x8341CC3C, then sub_834D2630 at 0x8341CC48, and the director reset at 0x8341CC60).
    - The script end also zeroes +0xA8 of the 44 agents (0x834D2730). It calls camera vfns 0x44 and 0x64(0), which clear the shot kill flag, (corrected) unless +0x1C9 is set (a8).
    - (added) After the flush nothing re-requests sub-state 2 before the next stoppage. +0x57A is set only by sub_834D1678 (0x834D16F4). Its only callers are STORYTELLER enter (0x8331ECB8), the waiting-script helper sub_834D4D28 (SYNCHING and the STORYTELLER period-end park), and sub_834D4BF8 (from the period transition sub_8331F150). It has no data reference.

    High (code); (corrected) medium-high that the flush leaves no request. Only direct stores and calls were traced; FE writers of game+0x30, such as the pause menu, are per copy anyway.
11. **Fights.** sub_833B8110 reports a fight from UIN+0x74, FightMachine (*0x83C716D4)+1 or a player's slot state (0x833B8128-0x833B8190). The restore clears UIN+0x74 (the block reset zeroes 0x1C4 bytes from +0x74 at 0x8340AD6C) but never calls the FightMachine reset sub_833D8FF8. Its only direct callers are the GOOF_OFF update (0x83327064), fight start (0x83327A78) and the GOOF_OFF cut-in (0x834CD650).
    - (corrected) In-step copies do not reliably reset it during GOOF_OFF. The GOOF_OFF call sits in the post-whistle branch (S+0x19 set, 0x83327014-0x8332704C), which a skip-barrier end can pre-empt.
    - (added) The fight update sub_833DEF68 also runs both halves of the reset inline (0x833DEFD0, 0x833DF500, 0x833DF7DC). It is called from sub_833E0098 (0x833E0BE0), which AI0 runs on every sub-state-1 A tick (0x8340A964).
    - After a fight stoppage (reason 0x13 → PREFIGHT, no GOOF_OFF), in-step copies keep whatever the fight left.
    - (added) The machine is 16 bytes (allocated in sub_833DE300). The reset writes +0, +1, +4 = −1, +8 and +0xC (0x833C7580-0x833C7598), and no pointer store into it was seen. So C1 should carry it, rather than any copy guessing whether to reset it.

    Medium.
12. **Cameras.** From R+1 the cut-in follows sim state on every copy: the faceoff camera pick clears it at age 1 (0x83433254) and the dispatcher re-creates it (a8 finding 10). Three per-copy inputs remain.
    - (a) The pre-faceoff cut-in is created only while S+0x16 == 0 (0x834C6CB4), and on X's A tick S+0x16 is still the copy's own value.
    - (b) The director target 0x83CB23E8+0x70 picks the cut-in branch at centre-ice faceoffs (a8 finding 11). Presentation code resets it (sub_834C2BD0 is also called from sub_834C8538, sub_834CDA50, sub_834D33A8 and sub_834D48F0; the rematch path is the only caller of sub_834C3960), so it is per copy everywhere. A shared patch should call sub_834C3960 at FACEOFF enter on every copy.
    - (c) A replay main camera (+0x1C0 ≥ 0x28 with cam+0x28, (corrected) and vfn 0x260 false) or a stale kill flag +0x1C8 makes vfn 0x25C true, and AI1 then kills every cut-in. The flush clears +0x1C8 unless +0x1C9 is set; cam+0x28 and +0x1C0 must be checked after X.

    Medium.

### D. Barrier participation, input layer and feeder

13. **Slotless copies** (spectators; a contained client still holds a slot, so it is a frozen player copy under findings 14 and 16) wrap SYNCHING update: off X they run only its non-exit branch (own 0x10, sub_834D4D28, the S+0x38 bail-out); at X they call the original. This removes early exits on stale 0x10 (finding 6). The flags the feeder builds must not carry the phantom valid entry (r8 finding 8). High (code).
14. **Marked player copies.** X needs the copy's own 0x10.
    - Host code ORs 0x10|0x200 into `*(*0x83D18BEC + 0x1C0 + 8·*0x83D18BF1)` after each A tick's SITCOM update; 0x8360D630 does the same write when that entry's valid byte is set.
    - It does so from the mark until (corrected) the A tick before X, not on it (the stock exit clears both on X), because the copy's own flow may clear the bits (0x8332630C, 0x83326FA8).
    - The copy holds before any record whose staged flags show 0x10 in every valid slot until the referee's X arrives, by capping the OCUQ count in sub_8313A808 (the C1 hold, f1-f2 claim 7).
    - (added) A marked copy that is already in SYNCHING needs finding 13's wrapper as well. Otherwise, once a held candidate turns out not to be X and is released, the stock update exits on it (finding 6).

    This refines the plan's C2: the client stands in for its own flow and is forced at the same record, and the server sets nothing. Medium.
15. **Consumed counts and stream index.** Forcing touches no comm state. The relay's consumed counts keep acting on a player copy's own queued inputs in the net pump, and the pump runs every pass even with no ticks due. The comm's decode bases (QM+0x19C+slot·0xFC) and Empty saved bytes (comm+0x31/+0x130+0x104·i) therefore stay current on any copy whose comm keeps running. What must align is the index. A frozen copy keeps it by popping, because the merge stops when the 400-record OCUQ is full and later records are lost (r8 finding 6; the per-slot push then drops them, 0x8313E6D8, r8 finding 5). High.
16. **Skipping records (frozen copy, spectator).** For each record before X: peek through OCUQ vfn 0xC (sub_8313D9E0, which runs the drop handler for each +0xA bit and the 0x40 release; r8 finding 12), copy its 12 flag entries to NHLInputSystem+0x14, apply its pads with sub_8360E5B0 to each lineup code's controller (the loop at 0x8360E86C-0x8360E97C), then pop twice (vfn 0x10, byte3 = 2). sub_8360E5B0 moves +0x14..+0x23 to +0x34 (0x8360E5E0), writes the new pad (0x8360E5FC) and updates the heading +0x58 when the stick passes the threshold (0x8360E69C). After the loop the controllers hold pad X−1 and the right heading, and X's staging shifts them as on every copy. The heading can date from any earlier record, so it cannot be set from X−1 alone. High (code); medium for the loop as a substitute.
17. **Frame-skip counter and A/B phase.** sub_828A0360 counts frames whose staged flags show 0x200 in every valid slot at +0x1C of its argument, skips frames 5 and 6, and resets on any other frame (0x828A03D4-0x828A03FC). The counter decides whether R is X+1 or X+2, so a frozen copy must advance it for both frames of each skipped record (or take the referee's value). X's first frame must be an A tick (0x82FEC060 false at X's staging, 0x8360E910), so a copy may freeze only between passes, which end on a pair boundary (digest-3 T8). High (code).
18. **Decode bases.** These are the feeder's 12 previous-state records (sequence, masks, 12 pads each) plus, in team modes, the per-index saved Empty bytes and the start gate (r8 findings 2 and 5). A feeder that starts mid-stream needs them as of X−1, because Versus pads are deltas and Empty repeats saved bytes. Simpler: the spectator relay forwards the referee's merged 0xFC records, which the spectator pushes with sub_8313DA90; then no decode bases exist. (corrected) Those records equal the players' except for padding when one slot is present and for timing-dependent repeated drop bits (r8 findings 6 and 14), not byte for byte. High for what they are; the forwarding choice is design.

### E. What stays wrong after R

19. **Rebuilt at R for every copy** (f3 findings 1-8): trajectories, puck, anim objects, AI slots, UIN block and control slots, physics caches. C1 plus finding 5's S copy and TS[0..1]+0x148 cover the milestone, the flow fields and the line path. Medium-high.
20. **Left per copy, from f3 (corrected: verified there):** stale OnIceSkater indices +0x1F8/+0x1FC (history-dependent slot sharing), event-history entries stamped before the take, PlayerAI +0x34..+0x48, LineChangeHUD +0xDC/+0xDD and its wall-clock stamps, (corrected) the adaptive-holder fields outside sub_83575F18's reset (+0x91C8..+0x91D0 among them, f3 finding 6), physics counters, both RNGs, heap layout. A drifted copy has divergent entries from before the take tick, which the prune at R (sub_833C5800, entries newer than AD+0xA8) keeps; a spectator has none. Medium/low.
21. **Added by F5:** (corrected) the FightMachine moves into C1 (finding 11). The director target, S+0x16 on X and the UIN outputs written on X's A tick (0x83CC54A0 block, 0x83CC6518 block) can differ for one tick, because UIN gating on X follows each copy's cut-in. A GAME_ON copy also skips the GOOF_OFF exit's zeroing of *(G+0x18C), a block the replay Misc section records, and the whistle handler's line-change executor calls, whose state outside the milestone is TS+0x148 (carried by C1) and LineChangeHUD (finding 20). The whistle's UIN-block writes (for example +0x42, +0x58) are reset at R by the block reset. Medium/low; only digests after R settle it.

### F. Mid-match spectator join

22. **Same mechanism, more preconditions.** The spectator loads from the stored setup (A3; s2-a3 finding 27), consumes records from Ready through load steps 25-28 (r8 finding 22), reaches PRE_GAME (the game-start reset sub_83326018 requests a take at 0x833261D4, so the manager holds a milestone and its patch offsets), holds between passes, skips to X through finding 16, and is forced at X from wherever its flow stands. C1 then loads at R. It also needs, as of X, the lineups (type 5), both GameTeam records (FE game-data type 6, which the per-tick copy-in reads), ControllerSettings for the lineup codes, and a QueueManager slot list without the slots dropped earlier (setup is never in the milestone). Every finding 20-21 and 23 residual applies in full, so f3's slot-index fix (clear +0x1F8/+0x1FC and retake after sub_83426750, on all copies) becomes required. Low-medium: no static blocker found, but A3 and the residuals are unproven.

### G. Added by verification

23. **(added) The sync-record counter is per copy and outside the milestone.**
    - sub_83210970 makes a sync record only when the byte (*0x83C19FD8)+0x3C0C is a multiple of 10 (0x83210998-0x832109A8), and increments it only while recording is on (0x83210A54-0x83210A64). Each record carries the NHLSimTimer game time.
    - Only sub_8320EC30 resets the counter (to 1, 0x8320EC78). It runs at queue creation (sub_83213BB8, 0x83213C10), on drops (sub_8313AAD0, 0x8313AB3C), and in the local builder while a drop is pending or a slot shows 0x8 (0x831430B4-0x8314317C). The fourth path is CommAPI vfn 0x78 = sub_83148E78, called by SITCOM_Resynch. That path resets only while the OnlineGame facade's byte +6 is 0 (0x83148EB4), then sets it (0x83148ECC). Only the facade's constructor sub_8314B170 clears that byte (0x8314B1A4), so this happens once per session.
    - So a copy that recorded a different number of frames since the last reset (a drifted GAME_ON copy, a frozen or joining copy) makes its records at different game times from in-step copies for the rest of the match. The host compares a game time only once every listed player's record is in (digest-1a C5), so a misaligned player copy can stop the game's check and starve the relay vote.
    - C1 should carry +0x3C0C/+0x3C0D. The referee captures them at its sub_83426430 entry, and the copy writes them at its own. This works if the referee ran the session's first Resynch reset with a facade present.
    - In the skip chain (finding 8, step 4), in-step copies may also make one record between X and R that the forced copy cannot match; the port's vote must tolerate that gap.

    Medium (code); the host-side effect is from digest-1a.

## Hooks or design for the build

Hooks use `REX_FUNC` / `__imp__` as in src/online/sync_vote.cpp. (corrected) 0x8360D630, 0x8360DAD8 and 0x8330CB70 have no .pdata entry in the image, but the port's generated code defines them (DEFINE_REX_FUNC in generated/default, with dispatch entries in nhllegacy_init.cpp). They can be called or wrapped like the others.

| Function | Address | Purpose |
|---|---|---|
| Milestone driver | sub_8337D6E0 (after) | (added) Marked copy, index == X: AD+0xC9 = 1 before the clock (finding 8, step 1) |
| SITCOM driver | sub_8330C830 | Marked copy, index == X: finding 8's steps 2-6 instead of the original; log the old state, sub-state and SM busy bits |
| SYNCHING enter / update | sub_8330D000 / sub_8330D2C8 | Slotless (corrected: and marked) copies: exit only at X (findings 13, 14). Referee: E = index at its SYNCHING enter, X = index of its call to sub_8330C920 (LR 0x8330D328); send both, plus S+0xC and game+0x38 |
| SITCOM_Resynch | sub_8330C920 | Log LR (0x8330D328 barrier, 0x83512974 rewind) and the index on every copy |
| STORYTELLER enter / PRE_FACEOFF enter | sub_8331EBF8 / sub_8331E750 (after) | Referee only: set bit 0x01000000 in S+0x24 (finding 6) |
| Period-end callback | sub_8330D1E0 (call) | (added) Referee only: at the STORYTELLER park (S+0x3C == 2), once a record without all-valid 0x10 has been consumed since the GOOF_OFF barrier (finding 6) |
| OCUQ count | sub_8313A808 | Hold before a candidate all-0x10 record until X is known (finding 14); C1 hold before R |
| Pop | sub_8360E988 | Index for every log line and for matching X |
| Restore entry | sub_83426430 | C1 bytes, mgr+0xC, mgr+0x10 = 0, TS[0..1]+0x148, S 0x00-0x47 (not +0x48), (added) the 16-byte FightMachine and (*0x83C19FD8)+0x3C0C/+0x3C0D, all captured at the referee's entry; compare game+0x2C/+0x30/+0x38 with the referee's |
| Script flush | sub_834D51B8, then sub_834D2630(SM, 0) (calls) | Step 2 of finding 8 (corrected: second script end as in the rematch) |
| FightMachine reset | sub_833D8FF8 (call) | Step 3 of finding 8, fight states only |
| Director reset | sub_834C3960 (call) | Shared patch at FACEOFF enter on every copy (finding 12b) |
| OCUQ peek / pop | sub_8313D9E0 / sub_8313A8B8 (calls) | Skipping records before X (finding 16) |
| Controller apply | sub_8360E5B0 (call) | Replay skipped pads (finding 16) |
| Frame skip | sub_828A0360 | Log the counter per frame; advance it for skipped records (finding 17) |
| Local flag word | `*0x83D18BEC`+0x1C0+8·slot | Marked player copies: OR in 0x10 and 0x200 after each A tick until the tick before X (finding 14) |

## Open questions for runtime experiments

1. F5 core: force a test copy at X from each starting state (GAME_ON by delaying its whistle, GOOF_OFF, STORYTELLER, PRE_FACEOFF, FIGHT) with C1 and the S copy. Are its per-tick digests equal to the referee's from R on, and for how long?
2. After the flush: SM +0x3EC/+0x568, +0x57A/+0x57B/+0x578, and game+0x2C/+0x30 on X, R and R+1..R+10. Does any copy request sub-state 2 after X?
3. With forced readiness, does the referee always enter SYNCHING before X? Does its milestone at R still equal in-step clients' (F2)?
4. vfn 0x280 on every A tick from X to the puck drop, on forced and in-step copies, with S+0x16, director +0x70, cam+0x28 and +0x1C0.
5. Residual hashes after R: +0x1F8/+0x1FC of the 40 players, event history, PlayerAI +0x34..+0x48, LineChangeHUD, FightMachine, the 0x83CC54A0 block and *(G+0x18C).
6. Frozen copy: after skipping N records, do the controllers (+0x14..+0x43, +0x58), the frame-skip counter and the A/B phase at X equal the referee's?
7. Marked player copy: does the host-raised 0x10 reach its next sent input every time, and how long does the hold before X last?
8. Spectator: A3 with stored setup, time from request to R, and the share of joins whose digests hold to the next faceoff.
9. (added) Sync records: after R on a forced player copy, do (*0x83C19FD8)+0x3C0C and the game times of its records match in-step copies'? Does the host's comparison stall after a forced faceoff?
10. (added) Period ends: with the referee calling sub_8330D1E0 after the stale tail, is the referee's X the players' exit record, including after a skipped GOOF_OFF?
11. (added) In-step copies: is SM+0x57A still set at X's B tick, and is game+0x2C 2 at R on any copy?

## Assumptions

- Static reading of the title-screen dump. Runtime values (sub-states, flags, game+0x38 = 1 online) are inferred from code.
- The setting is an online normal game: GameModeFlags+5 = 0, the online flag set, refereed, with the 2-player rewind off (plan 4.3).
- (corrected) f3-c1 now carries a verification table; its corrected claims are used.
- "Busy", "skip" and "ready" for the ScriptsManager bits come from the code paths cited; (corrected) script starts were traced through direct calls (sub_834D1678 has no data reference), and the internal script queue behind SM+0xDC was not.
- Rules other than the shootout path were not checked for the clock-running test (finding 7).
- Cross-references come from a heuristic scan plus two field-census scripts. Every cited site was read directly. Scratch scripts are in `<scratchpad>\re\work\forcedjoin` (fields.py, ptrfields.py, grepdis.py). (verifier) The SM+0x578, +0x3C0C and controller-field censuses are displacement scans over .text (`<scratchpad>\re\work\forcedjoin-verify\dispscan.py`), filtered by hand; they see only D-form accesses.
- (verifier) The FE interface `*0x83B6DD10` is taken to be absent on a headless referee, because only FE code sets it.

## Verification

Adversarial re-check against the image with the helper (static only). Verdicts apply to each claim as it now stands; "(corrected)" and "(added)" mark changed text above.

| Claim | Verdict | Evidence |
|---|---|---|
| Answer | CORRECTED | Follows findings 6, 8, 10, 11, 14 and 23. |
| 1 | CONFIRMED | Setter stores at 0x8330C8CC-0x8330C914; driver ages at 0x8330C878; AI0 switch 0x8340A6E4-0x8340A714 sends 0/1/2 to the driver calls cited, 3 to 0x8340A798, 4 to 0x8340A718, 5 to the epilogue. |
| 2 | CONFIRMED | 0x8330D2F0, 0x8330D300, 0x8330D314, 0x8330D324; the non-exit branch is online only (0x8330D33C); sub_834D4D28 tests SM +0x3EC/+0x568 bit 0x80 before 0x834D4DB4; Resynch 0x8330C960/0x8330C974/0x8330C97C. |
| 3 | CORRECTED | Everything after 0x8330D4A0 sits behind the online test (beq at 0x8330D4BC); FACEOFF enter stores 0x8331E8C8-0x8331E938 and the replay reset sub_833751B8 at 0x8331EA88 confirmed. |
| 4 | CORRECTED | Trigger 0x8351293C (any slot 0x8) and vfn 0x48 (0x83512948); no SITCOM test; sub_83408308 skips sub_83402CD0 in sub-states 0, 2, 3; 0x83410E44 → 0x8330CB70 stores 3 and age 0. |
| 5 | CORRECTED | +0x3C/+0x40/+0x44 stores only at 0x83326530, 0x83326548, 0x83326690-0x83326694 in the handler; getter 0x8330C998 has about 50 callers; 0x8330D868's callers are the three replay functions. The 9-byte list rests on digest-1a. |
| 6 | CORRECTED | sub_83328930: SM test 0x833289CC, park 0x83328AA4-0x83328B04 and 0x83328A2C-0x83328A54, flag wait 0x83328B08-0x83328B54, pause 0x83328B60-0x83328B80; sub_8330D1E0 sets +0x3C = 3 at 0x8330D20C; `*0x83B6DD10` stored by FE code at 0x829B0630. |
| 7 | CONFIRMED | sub_83481038 calls sub_83326280 (0x8348110C); sub_83504810 tests 0x8346F6B8 at 0x83504840; the whistle clears own 0x10 at 0x8332630C. Medium as stated. |
| 8 | CORRECTED | AI0 order: driver 0x8340A8B0, clock 0x8340A8F0, 0x8340A960/0x8340A964/0x8340A970, SITCOM 0x8340A978; sub_83488E48 returns while 0x833FB660 is true. Setter chain leaves age 0, then +1. Steps 2-4 per findings 10, 11, 23. |
| 9 | CONFIRMED | Table words 0x83AA5B28 + 16·s match every row; exits disassembled; GOOF_OFF exit's extra calls (0x8331EE70, 0x8331EF8C, 0x8331EFD8, 0x8331F008) added. |
| 10 | CORRECTED | Flush sets bit 0x10 at 0x834D51DC before its script end; gate 0x834D2860-0x834D2874; +0x578 stored only at 0x834D16CC/0x834D2058; script-start callers 0x8331ECB8, 0x834D4D18, 0x834D4DD0; B-tick re-request 0x834D3170-0x834D318C. |
| 11 | CORRECTED | GOOF_OFF reset inside the S+0x19 branch (0x83327014-0x83327064); inline halves in sub_833DEF68 reached from 0x833E0BE0; 0x10-byte allocation in sub_833DE300; field writes 0x833C7580-0x833C7598. |
| 12 | CORRECTED | 0x834C6CB4 calls 0x8330D758 (S+0x16 == 0); director-reset callers as cited, all on 0x83CB23E8; vfn 0x25C and vfn 0x64 details per a8. |
| 13 | CONFIRMED | Non-exit branch 0x8330D32C-0x8330D364; phantom entry per r8 finding 8. |
| 14 | CORRECTED | 0x8360D630 writes only when the entry's valid byte is set (0x8360D64C); clears at 0x8332630C/0x83326FA8. Added the wrapper for marked copies and the stop before X. |
| 15 | CONFIRMED | Image facts per r8 findings 1, 5 and 6; per-slot drop at 0x8313E6D8. The relay's consumed counts are plan design (UNVERIFIABLE here). |
| 16 | CONFIRMED | Flag copy 0x8360E834-0x8360E868, pad loop 0x8360E86C-0x8360E97C; heading +0x58 stored only by sub_8360DBB8 (init) and sub_8360E5B0; the INhlAISavedInputs calls in the loop are blr (r8). |
| 17 | CONFIRMED | All-0x200 test at 0x828A03C8, counter 0x828A03D4-0x828A03FC; skipped frames still pop (0x828AE1D0 runs each frame). |
| 18 | CORRECTED | "Byte-identical" narrowed per r8 findings 6 and 14. |
| 19 | CONFIRMED | Matches f3 claims 1-8 as verified there. |
| 20 | CORRECTED | f3 is verified now; holder fields per f3 claim 6. |
| 21 | CORRECTED | FightMachine moved to C1; *(G+0x18C) zeroing at 0x8331EFF4 and its replay recording (s2-a3) confirmed. |
| 22 | CONFIRMED | Take request 0x833261D4 and PRE_GAME setter 0x833261E8; the rest is design (low-medium). |
| 23 | ADDED | 0x83210998-0x832109A8 and 0x83210A54-0x83210A64; sub_8320EC30 sets the counter at 0x8320EC78; its callers 0x83148EC4 (gate 0x83148EB4, set 0x83148ECC, cleared only at 0x8314B1A4), 0x8313AB3C, 0x8314317C, 0x83213C10. |
| Hooks | CORRECTED | generated/default declares and defines sub_8360D630, sub_8360DAD8 and sub_8330CB70 (DEFINE_REX_FUNC). |
