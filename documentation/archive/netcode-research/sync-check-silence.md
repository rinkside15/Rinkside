# Why the game's sync check left no trace in E2 and E3

Question: E2 (Online Team Play, 2 copies) and E3 (Online Versus on the relay, 2 copies) logged no `[sync-check]` or `[sync-vote]` line. Was that because the game never completes a compare in these modes, or because our hook never fires?

Method: static reading of `src/online/sync_vote.cpp` and the other src hooks, the guest image (`<scratchpad>\re\ppc.py`, new scan `re\work\synccheck\immscan.py`), the built exe's strings, and the E2/E3 result data. **No game run.** Static evidence and the E3 relay tick logs settle the question, so the optional run was not used.

## Answer

Neither. The silence is what the hook prints when the check works and finds no mismatch in a match shorter than about 200 s of live play.

- `[sync-check] N records compared` prints only when the compare count reaches a multiple of 600 (sync_vote.cpp:65). The game makes one sync record per 10 A ticks (30 Hz), so about 3 per second of live play. 600 compares therefore need about 200 s of live play. E3 had about 140 s and E2 at most about 195 s. **CONFIRMED** for E3, **CONFIRMED-by-rate** for E2 (evidence below).
  - **[Verifier: CORRECTED]** The tag counter is a u8 (0x3C0C, `lbz`/`stb`), so after tag 250 the next record is tag 0, 6 ticks later: 26 records per 256 ticks, one per 9.85 ticks (tick-log gaps: 330 game-ms ×505 and 198 ×20 in on4). 600 records need about 5900 A ticks (about 197 s). Calibrated on E3 on1 (predicted 423.9, counted 423), E2's longest runs give about 592-595 records, not "at most about 585". All runs stay under 600, but E2 is only about 5 records (about 1.6 s) short. E3's largest count is 526 (on4), not 423.
- The mismatch lines (`[sync-check] record ... out of step` and `[sync-vote] ...`, sync_vote.cpp:101, :108) print only when the game's compare returns 2-4. E2 and E3 found no state divergence in play (E2/E3 digests), so no mismatch line was expected.
- Nothing in our src/, the relay mode or the OSDK mode disables recording or compares. **CONFIRMED** statically (below). One runtime value, QM+4, is inferred rather than observed (**HYPOTHESIS**, see the gate list).
- Not proven at runtime: that at least one compare completed in these runs. The hook has no line that would show it below 600.

## Evidence

### 1. The hook is built in and passes the result through
- The exe `D:\rinkside-wt\exp\repo\out\build\win-amd64-vk-opt\nhllegacy.exe` contains all three format strings (`[sync-check] {} records compared...`, `[sync-check] record {}...`, `[sync-vote] record {}...`). **CONFIRMED** (grep on the exe).
- There is no map file. The override uses the same `REX_FUNC` / `__imp__` mechanism as the probe hooks, and those fired in the same build (they wrote the E2/E3 probe digest CSVs). Firing of the sync_vote hooks themselves is **HYPOTHESIS** (no line is printed below 600 compares).
- The exp tree's `src/online/sync_vote.cpp` matches fb42117 apart from line endings.
- The hooks: sub_831417E0 stores the manager and passes through. sub_8320E8C0 counts and logs, and forces result 1 only with 3 or more listed players (sync_vote.cpp:112). sub_8320ECA0 adds the checker's own records to its input only with 3 or more players (:131). With 2 players nothing is changed. **CONFIRMED** (code).
- Other src hooks on this path: desync_trace.cpp hooks sub_835443F8 and sub_8320EDB0 (the record push). Both call the original unchanged (desync_trace.cpp:168-169, :191-230). No src file hooks sub_83141D38, sub_8313AFA8, sub_8352C928, sub_8337D6E0, sub_83142DF0, sub_8313E540, sub_832107D8, sub_8320EA38, sub_8320EB90, sub_8320E830 or sub_8320EC30. No src file writes GameModeFlags 0x83AC5F60. The NHL_DET_* switches (det_clock, sim_camera_gate, sim_sync_jobs) and netplay_hooks.cpp touch none of these addresses. **CONFIRMED** (grep over `src` for every address above).

### 2. When the game records (sender side)
- Call site: the milestone driver sub_8337D6E0 (AI0, sub-states 0-2; AI0 runs on A ticks only, a8 note) calls IDesyncTracking vfn 0x1C at 0x8337D7FC. It does so only if `GameModeFlags(0x83AC5F60)+0x10 != 0` (0x8337D7B4-0x8337D7C4), the service from 0x8289F470 exists, and that service's vfn 0x1C returns 0 (0x8337D7C8-0x8337D7E8). **CONFIRMED** (disassembly).
- sub_83210970 (vfn 0x1C target through the thunk 0x83213AD0):
  - It records when sub_8352C928 is true, that is, when recording is on (*0x83AE83B4 bytes +0/+1, cleared by TakeMilestone, set by SynchFrameData) and the SITCOM state is live (0x8330CB90).
    - **[Verifier: CORRECTED]** sub_8352C928 returns 1 when bytes +1 and +0 are non-zero and either 0x8330CB90 returns false or 0x833B8238 returns true (0x8352C934-0x8352C97C). A live SITCOM state is not required. When 0x8330CB90 is true, 0x833B8238 must also be true.
  - It records only when the u8 counter (*0x83C19FD8)+0x3C0C is a multiple of 10 (0x83210998-0x832109A8). The counter advances only while recording is on (0x83210A54-0x83210A64). **[Verifier: CONFIRMED, with a note]** Because the counter is a u8, it wraps from 255 to 0, and 0 also counts as a multiple of 10. Records come every 10 ticks, except for one 6-tick gap per 256 ticks.
  - Record: {tag = counter, byte1 = start flag taken from +0x3C0D (0x83210A04-0x83210A18), state, NHLSimTimer game time}. sub_8320EDB0 pushes it (0x83210A24).
  - **CONFIRMED** (disassembly).
- sub_8320EC30 resets the queue and sets the counter and start flag to 1 (0x8320EC60-0x8320EC7C). Its callers: sub_8313AAD0, the builder sub_83142DF0, sub_831438D0, sub_83148E78, sub_832107A0 and sub_83213BB8. **CONFIRMED.**

### 3. When the game compares (checker side)
Gates in order, all from disassembly:
1. sub_83141D38, called only from the input builder (0x83142EA8):
   - QM+0xD8C == 0;
   - no slot has flag 8 pending (sub_8360DB20 on *(0x83D18BE8)+0x14 with 8);
   - QM+0xD74 == the local slot byte 0x83D18BF1 (0x83141D48-0x83141D8C).
   **CONFIRMED.**
2. sub_831417E0:
   - n = sub_8320EB90(ring *0x83C19FD4, QM+0x44, QM+0x4C), the number of ready records;
   - for each ready record, it calls sub_83210890 only while QM+4 == 0 (0x83141814-0x8314181C);
   - a result other than 1 calls sub_83140D78, sub_83562650 and sub_8313AFA8 (the desync count and flag 8).
   **CONFIRMED.**
   - QM+4 == 1 also makes the input handler drop every input (0x8313E590, r8 note 5). **[Verifier: CORRECTED]** The drop applies to message types 3 and 4 (0x8313E580-0x8313E598), not to every input. The inference still holds as long as those are the gameplay inputs. Both runs played in lockstep, so QM+4 was not 1 in play. That it was exactly 0 is **HYPOTHESIS**.
3. sub_83210890 compares only while the ring's armed byte ring+0x2D040 is set (0x832108A4-0x832108BC):
   - result 1 advances the read index ring+0x2D03C modulo 0x500 (0x8321090C-0x8321092C) and loops;
   - result 0 (not every record is in) stops for now;
   - results 2-4 clear the armed byte (0x83210900-0x83210904) and reset the ring through sub_8320E830, which clears the armed byte, the 12 per-slot started bytes ring+0x2D000+i and the read index (0x8320E850-0x8320E8AC).
   **CONFIRMED.**
4. Arming happens in sub_8320EA38, the per-slot record push:
   - a slot's records are dropped until one arrives with byte1 bit 0 (the start flag) set (0x8320EA84-0x8320EAA8);
   - that record marks the slot started (0x8320EAB0);
   - the ring is armed once every listed slot (list entry != -1) has started (0x8320EAB4-0x8320EAF0).
   **CONFIRMED.**
5. None of these functions reads the OSDK mode word (0x83C172E4), the comm type or a dist field (dist+0x5E0, server mode). The mode reaches the check only through which slots are listed and who sends records. **CONFIRMED** (the full disassembly of sub_83141D38, sub_831417E0, sub_83210890, sub_8320EA38 and sub_8320E830 reads only QM, ring and slot-table fields).

### 4. What the E3 relay tick logs show (Versus on the relay, 2 copies)
`results\e3\<run>\ticklog\*.jsonl` stores every relayed input. Inputs of 20 bytes or more carry a 12-byte sync record.

| Run | Inputs with records | Sender slots | Ticks | Notes |
|---|---|---|---|---|
| on1 | 423 | {1} only | 3193-7222 | last game time 0x218E5 = 137 s |
| on4 | 266 | {1} | 3211-7229 | some inputs carry 3 records (after holds) |
| off1 | 418 | {1} | 3196-7377 | |
| off4 | 121 | {1} | 4312-7203 | |

**[Verifier: CORRECTED]** The column counts inputs, not records. Inputs after holds carry up to 6 records (payloads of 80-86 bytes). Records were counted by stripping 12-byte records off the end of each payload of 20 bytes or more and checking that tags step by 10 (mod 256) and game time strictly increases. That gives on1 423, on4 526, off1 418 and off4 244 unique records, with no tag breaks or duplicates. Exactly one record per run has the start flag. The last game times are 137.4 s, 170.9 s, 135.8 s and 79.3 s. All counts are under 600.

- The first record of each run is `0a 01 00 00 bfb40850 00000129`: tag 10, **start flag 1**, game time 297. Records then follow every 10 ticks, about 330 game-time units apart. **CONFIRMED** (decoded from the tick log).
- So slot 1 recorded and sent from first play on, with the start flag that arms the checker's ring.
- Slot 0 sent none. That fits slot 0 being the checker, which keeps its own records (sub_83142DF0 scratch path, sync_vote.cpp:115-120). Slot 0 being the checker is **HYPOTHESIS**; the one-sided sending is CONFIRMED.
- In on1, about 420 records over about 137 s of game time is far below 600, so the counter could not print even if every record was compared. **CONFIRMED.**

### 5. E2 (Team Play, 2 copies) by rate
- No tick log was kept, so the record count is inferred.
- In E3, records ≈ (last digest index - kickoff index) / 10: on1 gives (5147-974)/10 = 417 against 423 counted.
- E2 runs give (6796-949)/10 ≈ 585 at most (results\e2\*\compare.txt). a2 also had a 13 s stoppage (index 4948-5342) with no records.
- All E2 runs are therefore under 600. **CONFIRMED-by-rate.** The exact count is **HYPOTHESIS**.
- **[Verifier: CORRECTED]** With the u8 wrap, the records are about (play ticks - 9) / 9.846 + 1. This reproduces E3 on1 (423.9 predicted, 423 counted). For E2 it gives a2 595, a3/a4/b3 594, b4 594 and b2 592, using the common index range. b2's p2 digest runs on to 6833, but compares are bounded by the copy with fewer records. The conclusion holds only if E2 Team Play makes no records before kickoff, as in E3 (first record: tag 10, game time 297). That is **HYPOTHESIS** for Team Play. A pre-kickoff record stream of more than about 5 records would put a run over 600.
- **[Verifier]** The "13 s stoppage with no records" in a2 is not observable: E2 has no tick log. Whether records pause during a stoppage does not change the upper bound, which is at most one record per 9.85 A ticks counted from kickoff.
- Team Play uses the multi comm, but the gates above do not depend on the comm (3.5).

## What this means for drift detection (plan section 4.2 Detect)

- The game's check is alive in 2-player relay play as far as static evidence goes. The relay mode and the OSDK mode do not switch it off.
- Our 2-player logging cannot show it working:
  - nothing prints below 600 compares;
  - only the checker copy logs anything, and the non-checker's log can never show a mismatch;
  - after a mismatch, the game resets the ring and stops comparing until every slot sends a new start-flag record. `differed` therefore counts mismatch events, not differing records.
- So "no line" in a short match means nothing. Section 4.2 calls these records "a logged second opinion". Today that holds only for mismatches, and only in the checker's log.
- The coarse value (puck float bits plus floor sums, every 10 A ticks) is still blind to sub-unit drift. That is unchanged and already noted in facts.md 7. The fine digest (D2 / probe) remains the real detector, and E2/E3 used it.
- For 2-player refereed play the plan neutralises the game's check. Before Phase 4 it is the only in-game detector in Versus/HUT, so its logging should be made reliable.
- The relay tick log already holds the non-checker's records. Any relay-side comparison needs the checker's records too. Today the checker sends them only with 3 or more players (sync_vote.cpp:131).

## Minimal change to make a mismatch visible in 2-player and team matches

1. **Make the count visible** (sync_vote.cpp:65, one line). Print on the first compare and then every 100 compares, about every 33 s of play:
   ```cpp
   if (compared == 1 || compared % 100 == 0)
   ```
   A run of any length then shows whether compares run, and that "0 differed" was measured. The mismatch WARN lines already exist for 2 players (:101) and for 3 or more (:108).
2. **Optional, for relay-side and offline diffing.** Drop the `players < 3` return in the sub_8320ECA0 hook (sync_vote.cpp:131), so the checker also sends its records in 2-player games.
   - Only the checker pushes received records into its ring (0x8313E5E8-0x8313E6B0, l5 note 11), so the other copy ignores them.
   - Each relayed input with records grows by 12 bytes, about 3 times per second.
   - The relay tick log then has both copies' records, and a mismatch is visible on the server without the checker's log. SyncVote still does not vote with 2.
   - This changes what goes on the wire, so it needs a Versus run before it ships.
3. **Not needed:** any change to the relay, the OSDK mode or the determinism switches. None of them gates the check.

## Verification status
- Verified statically: every gate address above; the hook and string presence in the exe; no src hook or write on the record/compare path.
- Verified from data: E3 record counts, sender slot and the start flag (tick logs); E2/E3 run lengths (compare.txt).
- Not verified at runtime:
  - that compares completed (no counter line below 600);
  - that QM+4 == 0 in play;
  - which copy was the checker in E2;
  - the exact E2 record count.
- Proposed check: one `otp_match.ps1 -Seconds 300` run with the unchanged build. Its 300 s of play (about 900 records) would print the 600 line if compares run. Better: make change 1 first, and any run of the default length answers it.

## Assumptions
- AI0 (and so sub_83210970) runs once per 30 Hz A tick, per a8-camera-gating.md. The tick-log rate (one record per 10 relay ticks) agrees.
- A ≥20-byte relayed input means one carrying sync records. The decoded tag, flag and game-time fields support this.
- E2's kickoff index ≈ the first record, as measured in E3 on1 (play event at tick ≈3190, first record at tick 3193).
- The `REX_FUNC` override replaces the generated function for every caller, as for the probe hooks that demonstrably fire.

## Verification (adversarial re-check, static and data only, no game run)

| Claim | Verdict | Evidence |
|---|---|---|
| Counter line only at multiples of 600 compares; only results 1-4 counted | CONFIRMED | sync_vote.cpp:62-66; sub_8320E8C0 has one caller, 0x832108E4 |
| One record per 10 A ticks (counter mod 10) | CORRECTED | 0x83210998-0x832109A8 confirmed, but the counter is a u8 (0x8321098C `lbz`, 0x83210A64 `stb`). Its wrap gives 26 records per 256 ticks. Tick-log gaps: 330 and 198 game-ms |
| Tag = counter, start flag from +0x3C0D, pushed by sub_8320EDB0 | CONFIRMED | 0x832109B4, 0x83210A04-0x83210A18, 0x83210A24 |
| sub_8352C928 = recording on AND SITCOM live | CORRECTED | 0x8352C934-0x8352C97C: +1 && +0 && (!0x8330CB90() \|\| 0x833B8238()) |
| Recording call gated by GameModeFlags+0x10, service vfn 0x1C | CONFIRMED | 0x8337D7B4-0x8337D7FC |
| Queue reset sets counter and start flag to 1 | CONFIRMED | sub_8320EC30 0x8320EC78/0x8320EC7C |
| Gate: QM+0xD8C==0, no flag 8, QM+0xD74 == byte 0x83D18BF1 | CONFIRMED | 0x83141D48-0x83141D8C (lis -0x7C2E, -0x740F = 0x83D18BF1); only caller 0x83142EA8 |
| QM+4 == 0 gates each compare | CONFIRMED | 0x83141814-0x8314181C |
| QM+4 == 1 drops every input | CORRECTED | 0x8313E580-0x8313E598: message types 3/4 only |
| Armed byte ring+0x2D040; results 2-4 clear it and reset via sub_8320E830 | CONFIRMED | 0x8321089C-0x832108BC, 0x83210900-0x83210904, 0x83210958; sub_8320E830 clears +0x2D000[12], +0x2D040, +0x2D03C (0x8320E850-0x8320E8AC) |
| Arming needs a start-flag record from every listed slot | CONFIRMED | 0x8320EA84-0x8320EAF0 |
| Only the checker pushes received records into its ring | CONFIRMED | 0x8313E5E8-0x8313E6B0 (QM+0xD74 == 0x83D18BF1 before sub_832107D8); sub_832107D8 also needs count >= 2 and byte1 bit 0x80 (0x832107F4, 0x83210810) |
| Compare chain reads no OSDK mode / comm / dist field | CONFIRMED | full disassembly of sub_83141D38, sub_831417E0, sub_83210890, sub_8320EA38 and sub_8320E830: only QM, ring and slot-table offsets, plus 0x83D18BE8/0x83D18BF1 |
| No src hook or write on the path; desync_trace passes through | CONFIRMED | grep over src for the 23 addresses; desync_trace.cpp:168-169, :191-230 call `__imp__` unchanged; generated callers call `sub_8320E8C0` by symbol (recomp.116.cpp:59553) |
| Exp build = fb42117 sync_vote.cpp; strings in exe | CONFIRMED | diff (line endings ignored) identical; exe contains both format strings |
| INFO lines reach the log | CONFIRMED | e3/on1/nhllegacy_p1.log has `[info]` lines from src hooks; not filtered |
| E3: 423/266/418/121 records, slot 1 only, start flag on first | CORRECTED | those are inputs; records 423/526/418/244 (6 per input after holds); slot 1 only and one start flag per run confirmed |
| E3 under 600 | CONFIRMED | max 526 |
| E2 at most ~585 records | CORRECTED | ~592-595 with the u8 wrap (calibrated on on1); under 600 by ~5, assuming no pre-kickoff records in Team Play (HYPOTHESIS) |
| E2/E3 show no divergence in play | CONFIRMED | compare.txt: only start-up puck row and the `state` heap-pointer column differ (e2/result.md:16-31) |
| Hooks fire; any compare completed; QM+4 == 0; which copy is checker | HYPOTHESIS (unchanged) | not observable without a run |

**Corrected conclusion:** the note stands. Silence is consistent with a working check that found no mismatch: no compare count reached 600, and nothing in src or the modes disables the check. The E2 margin is thin (about 595 against 600), so the counter-line threshold, not the game, explains the silence there only by about 1.6 s of play. Change 1 (print at compare 1 and every 100) is still the right way to turn this inference into an observation. A plain `-Seconds 300` run would also settle it, since 300 s gives about 900 records.
