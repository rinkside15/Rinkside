# L5 side finding: why a held Versus player goes silent after the hold

Status: static reading of the image plus the existing E3 data (on4, off4, on1). No new run was made. The note is not committed.

Labels: **CONFIRMED** means read in the code (guest address) or shown in a data file. **HYPOTHESIS** means inferred and not yet shown.

Adversarial check (2026-11-04, read-only, no run): each checked claim carries a `[verify: ...]` tag, and the Verification table at the end gives the evidence. The root cause holds. The corrections are to counts, two test criteria, and a stock flow-control window the note missed. Scripts are in scratchpad\re\work\l5-verify (gaps.py, recs.py, rate.py, tick.py, steady.py, cum.py).

## Question

In E3, copy 2's uplink was held for 4 s every 30 s on the relay (Online Versus, VersusOnGameServer on). After each hold, about 11 s after it ended, copy 2 sent no inputs for 5-9 s, and the relay logged "inputs received 0" while the link stayed up. This did not happen with 1 s holds.

- What causes the silence?
- Is the relay's hold model realistic, or does it create the problem?
- Would 4 s of real packet loss do the same?

## Answer

The silence comes from the game's input send clock. The relay's hold model does not cause it.

1. **The client has a debit clock.** In server mode, the game's NetGameDist send clock moves forward by exactly one rate (34 ms) for every input the dist accepts, with no clamp to the current time (`uInpNext += rate`).
2. **The hold puts the clock behind.** During a hold, copy 2 builds about 32 inputs (about 1.1 s) and then stops, so its clock falls about 3 s behind wall time. [verify: CORRECTED, 32 not 29; see finding 7]
3. **The release starts a spin.** After the release, the clock is behind, so the due check passes on every pass and the builder builds a new input each time. The check does not test whether the dist's 64-entry send ring is full. The ring takes at most about 62 inputs the relay has not consumed, so the extra inputs wait in a game-side queue. About 550-650 inputs are built in about 2 s of game time.
4. **The backlog drains for about 10 s.** The relay consumes those inputs at 60/s, with a catch-up tick after every tick, so its queue stays at 59-61. Both screens fast-forward at 2x during this time, and the held player's pad is replayed from that 2 s burst.
5. **Every accepted input is charged 34 ms.** When the backlog is gone, the send clock is about 7 s ahead of wall time, so the builder stays silent until wall time catches up.
6. **Over the whole span, the count matches the clock exactly.** From the last input before each hold to the first input after the silence, copy 2 sent exactly one input per 34.0 ms (10 of 10 spans, below).

**Real outages.** A real 4 s outage on either link direction should do the same. So should any client stall longer than about 1-2 s. All of these leave the send clock behind, and the spin follows. This is a HYPOTHESIS: it follows from the mechanism, but no such run was made.

**The relay's part.** The relay's LagSim hold only supplies the outage. The relay does shape what follows: its catch-up ticks set the 60/s drain and the 2x fast-forward.

**Why 1 s holds are safe.** The client never stops building during a 1 s hold, so its clock never falls behind.

## Findings

### The client send clock (code)

1. **CONFIRMED: the due check.** The builder runs only when the dist says a send is due.
   - Chain: sub_83145AA0 (every sim tick and pass, 0x83145AE4) → sub_8313A930 → sub_8313A5C8 → sub_83211348 (0x8313A65C).
   - sub_83211348 calls NetGameDistInputCheck sub_82583C78 and returns 1 only when the reported delay is 0 (0x8321140C-0x8321141C).
   - In InputCheck, the delay is max(0, uInpNext [dist+0x5B8] − now) (0x82583E0C-0x82583E24).
   - It reports "not ready" (10) only when the out ring's sent index [0x210] ≠ its write index [0x214], or byte 0x1A7E is 0 (0x82583E38-0x82583E54).
   - There is no ring-full test.
   - [verify: CONFIRMED for server mode. CORRECTED by omission: the stock InputCheck does have a flow-control window, but only in peer mode. At 0x82583D80-0x82583E08, when [0x5E0] is clear and the unconsumed count (0x214 − (0x420+0x428)) mod 64 exceeds the window [0x5A8], it pushes uInpNext to now + rate/2. The window is computed at 0x82583CE0-0x82583D54 from field 0x444 (likely RTT) and the rate, doubled in server mode (0x82583D04), clamped to [0x5AC, 0x5B0] (NetGameDistControl 'mini'/'maxi', sub_82583F90), and capped at 500/rate, about 14 inputs. The server-mode branch at 0x82583D88 skips it. Separately, sub_83211348 has a 66 ms local-timer path (byte 0x21, 0x832113AC-0x832113F8) that bypasses InputCheck. Versus does not use it: the measured rate is 34 ms.]
2. **CONFIRMED: the send.** In _NetGameDistSendInput sub_825829F0:
   - With the multi flag [0x5E4] clear, which is the Versus 2-player comm, the send returns −2 when the ring is full ("iNext %d and iBeg %d", 0x82582A3C-0x82582AC8). This happens before the clock update.
   - On success it adds the rate to uInpNext (0x82582B80-0x82582B94).
   - The clamp to [now + rate/2, now + 2·rate] runs only when server mode [0x5E0] is clear (bne at 0x82582B98, clamp at 0x82582B9C-0x82582BC8).
   - On the relay [0x5E0] is set (l5-versus-empty finding 2), so the clock is never pulled back to now.
   - [verify: CONFIRMED at every address listed. Addition: a second −2 exit at 0x82582AD0-0x82582AE4 ("iNext ... m_out.m_beg": next write index equals the sent index 0x210) also returns before the clock update, and it applies with or without the multi flag. After the ring write, the pump loop at 0x82582BD0-0x82582CA8 hands queued entries to sendproc [0x5C4]. It stops when sendproc returns 0 and leaves 0x210 behind 0x214. That is the state InputCheck reports as "not ready", which fits finding 8.]
3. **CONFIRMED: the ring frees only on consumed counts.** The own-input pointer moves only through consumed counts in InputQuery sub_82583288:
   - +n−1 at 0x82583628-0x82583650;
   - −1 when the count is 0 (0x825836CC-0x825836FC);
   - +1 per packet at 0x8258372C-0x82583764.

   So the ring fills when the relay consumes nothing for about 62 inputs (about 2.1 s), and it frees at the relay's consumption rate.

   [verify: CONFIRMED. The only other writers of 0x420/0x428 are the multi path (sub_825837D0 at 0x82583AB0) and the NetGameDistControl 'clri' reset (0x82583FB8-0x82583FD4, which also zeroes uInpNext).]
4. **Built inputs are not lost when the dist rejects them.**
   - **CONFIRMED (data):** the tag byte (payload byte 1) steps by 2 with no gap through every hold and catch-up in on4.
   - **HYPOTHESIS (location):** the builder pushes each built input as a "MessageData" (ctor sub_831458B0) into a vector at *(QM+0x38)+8 (0x83142FD0-0x83143018 and 0x83143224-0x8314326C). That vector is the likely queue. I did not find the code that drains it into comm vfn 0x1C (sub_8320EF50).
   - [verify: tag steps CONFIRMED: 0 steps ≠ 2 in on4, off4 and on1 (gaps.py). vfn 0x1C CONFIRMED at vtable 0x8217D2DC+0x1C = 0x8217D2F8 → sub_8320EF50 → sub_82583778 → sub_825829F0. It returns 2 on success and 0 on any failure, including −2 (0x8320EFA4-0x8320EFB4), so the caller can tell a rejection and retry. The queue's location stays HYPOTHESIS.]
5. **CONFIRMED (data): the rate is 34 ms, not 32.** Steady production is 33.91-34.09 ms per input in both runs (INPUTDUMP), against the relay's 33.33 ms tick.
   - Side effect: each Versus player starves the relay of about 0.6 ticks/s ("starved ticks" 2-4 per 5 s in NETSTATS for both slots). With repeat on, those ticks repeat the last input.
   - [verify: CONFIRMED: 300-input windows without gaps run 33.88-34.11 ms per input for slot 0 in all four runs and for slot 1 outside the holds (steady.py). Starved ticks CORRECTED to 1-3 per 5 s in on1 NETSTATS, with 147-148 inputs received per 150 ticks. That still fits the ~2% figure.]
   - HYPOTHESIS: 34 = 2·int(1000/(2·29.4 Hz)) from the game-speed table (digest-2a), not OnlineManager's 0x20.

### What the E3 data shows (on4 unless noted)

6. **CONFIRMED: the send clock is exact.** Over each span from the last pre-hold input to the first input after the silence, copy 2 sent:
   - on4: 590, 649, 668, 565 and 454 inputs in 20.05, 22.04, 22.70, 19.21 and 15.41 s, which is 33.94-34.00 ms per input;
   - off4: 744, 637, 729, 735 and 643 inputs, which is 33.95-34.01 ms per input.

   After the silence, copy 2's cumulative input count equals copy 1's (excess against 30 Hz: −31.8 for both at +58 s, and −49.0 for both at +88.6 s). The silence is the clock paying back the burst.

   [verify: CONFIRMED. All 10 span counts and times reproduce exactly (gaps.py). At the first input after each of the 10 silences, slot 1's count minus slot 0's is −1 to 0. At each release it is 116-118, about 4 s / 34 ms (cum.py). The −31.8/−49.0 excess figures were not rechecked.]
7. **CONFIRMED: the burst was built in a short stretch of game time.** Every Guaranteed input carries the pending sync records (each record's first byte is an A-tick counter, one record per 10 A ticks; at most 6 records per input).
   - In normal play there is one record every 10 inputs.
   - **Hold of 09:11:45.**
     - Inputs 1-29 of the hold carry records 32, 3C and 46 at the normal spacing.
     - The 30th and 31st carry 50-82 and 8C-A0, a 3 s backlog. So the builder stopped after about 29 inputs (about 1 s) and resumed at the release.
     - [verify: CORRECTED count. The hold's inputs are on4 slot 1 indexes 1217-1248, which is 32 inputs at normal spacing (records 32, 3C and 46 at 1225, 1235 and 1245; 1246-1248 have none). The backlog inputs are the 33rd and 34th (1249: 50-82; 1250: 8C-A0). So the builder stopped after about 32 inputs (1.09 s). The 9-record, 90 A-tick, 3 s backlog is CONFIRMED (recs.py).]
     - The next ~555 inputs span only records AA to 0A (about 100 A ticks).
     - The relay then took 10 s to receive them.
   - **After each long silence**, the first 7-13 inputs each carry 6 records (on4 inputs 1866-1878, 2768-2780, 3548-3558, 4320-4327). That is about 16 s of game time with no input built. The same pattern appears in off4 (2827-2836, 3715-3724).
   - Every 4 s hold in on4 shows the same "30th input carries the backlog" pattern.
   - [verify: ~555 inputs spanning records AA-0A CONFIRMED (indexes 1283-1838, at 50-60 inputs per 10 A ticks). Runs of 6-record inputs CONFIRMED: on4 has 13, 13, 10 and 7; off4 has 10 and 10. My indexes are 0-based, one lower than the note's. "16 s of game time" CORRECTED: it is about 16 s of wall time with no build (about 09:11:51 to 09:12:07.4). That is about 77 records, roughly 770 A ticks or about 26 s of game time at 30 A ticks/s, because about 8 s of it ran at 2x. The predicted figure is about 730 A ticks. The "33rd/34th input" backlog pattern CONFIRMED for the holds at 09:11:45, 12:15, 12:45, 13:15 and 13:45. The first hold (09:11:15) carries no sync records (they had not started yet), but its silence (7.23 s) and its span arithmetic match the others. So the mechanism does not depend on sync records.]
8. **HYPOTHESIS: why building stops about 1 s into the hold.**
   - It is not the 62-input ring: only about 30 inputs were outstanding.
   - The likely cause is the link refusing new packets once about 30 inputs plus sync packets are unacknowledged. The ring's sent index then lags its write index, and InputCheck reports "not ready" (0x82583E38-0x82583E54).
   - Either way the clock stops, because it moves only on accepted sends.
   - [verify: still HYPOTHESIS. The code path exists (sendproc returns 0 → pump loop exits at 0x82582C64-0x82582C68 → 0x210 ≠ 0x214 → InputCheck reports 10 at 0x82583E38-0x82583E54). The ~32-packet link window itself was not found.]
9. **CONFIRMED: both screens run at 2x for the whole catch-up.** In samples.csv, both copies' digest index rises 60 rows/s from +120 s to +130.5 s, against 30 rows/s outside it.
   - The relay tick log shows catch-up ticks (`cu`) at 15 per 0.5 s over the same span, each taking one slot 1 input.
   - The relay queue for slot 1 stays at 59-61 (INPUTDUMP `q`) until the end.
   - E3's frames/s table does not cover this window, because hold_rate.py measures only across the hold itself. So "the held copy and the other copy keep 59-71 frames/s" misses a 10 s period at 120 frames/s after every 4 s hold.
   - [verify: CONFIRMED for the 09:11:45 hold. In samples.csv, both copies gain 60 index/s from 09:11:49 to 09:11:59 and 30/s otherwise (rate.py). In the tick log, 09:11:50-09:11:59 has 59-61 ticks/s with 30 `cu`/s and every slot 1 entry kind 2 (tick.py). Relay `q` CORRECTED to 58-61 (58 at indexes 1283 and 1549).]
10. **CONFIRMED: the burst size fits the clock arithmetic.**
    - At the release, the clock is about 3 s behind. About 32 ring slots are free and are filled at once, paying about 1.1 s.
    - The rest closes at 60 × 0.034 − 1 = 1.04 s per second, so the spin lasts about 1.8 s. That matches the record span in finding 7 at 2x game speed.
    - The leftover queue, about 480 inputs, drains at 60/s in about 8 s. It leaves the clock 480 × (34 − 16.7) ms ≈ 8 s ahead. 7.2-8.6 s of silence was observed.
    - The arithmetic check is CONFIRMED; the burst rate (builds per pass, about 200-350/s) is inferred.
    - [verify: arithmetic CONFIRMED for the 09:11:45 hold, where the prediction is about 8.3 s and the observed silence is 8.23 s. About 30 ring slots are free at the release, not 32 (62 − 32 held). "7.2-8.6 s observed" CORRECTED: on4 silences are 4.84, 6.81, 7.23, 8.23 and 8.57 s, and off4's are 8.08-9.86 s. The spread follows the burst size (454-668 inputs per span).]
11. **CONFIRMED: no silence with 1 s holds.** on1 has no inter-arrival gap over 2 s outside the holds. [verify: CONFIRMED. on1 slot 1 has no gap over 1.5 s anywhere, holds included. It does show short catch-up windows of 31-33 ms per input after holds.] A 1 s hold stays under the ~1 s point where building stops (finding 8), so the clock never falls behind.
12. **HYPOTHESIS: why "stock" freezes for only about 3 s.** In off4, the stock comm keeps merging the slot 1 records that catch-up delivered early, so both screens freeze only for the silence minus that lead. The lead may be capped by QueueManager's 200-entry queue: silences of 8-9.9 s minus a 3 s freeze is about 150-200 records. Untested. It may also bear on off4's 25-index stream offset (E3 note 3).

### The relay's hold model

13. **CONFIRMED: what LagSim does.** `dir=up,hitch=30:4000` holds every uplink packet from 127.0.0.3 for up to 4 s and then delivers them in order, back to back (LagProfile.Next adds `HitchMs − intoHitch`; LagSim.Link keeps order through `_lastDueIn`). Nothing is dropped.
    - During the hold the relay sees nothing from copy 2: no inputs, acks or syncs.
    - It keeps ticking with Empty for slot 1, and resends to copy 2 every 300 ms ("retransmits 272" in the hold window). That costs only downlink load.
    - [verify: hold-and-deliver CONFIRMED in tools\zamboni\ZamboniDedicated\LagProfile.cs:131-135 and LagSim.cs:80-95. With loss 0 and no burst, Next never returns null. Slot 1 is all Empty from 09:11:46 to 09:11:48 (tick.py). The 300 ms resend figure was not checked.]
14. **HYPOTHESIS: real loss does the same.** The client only sees "nothing acknowledged and nothing consumed for N seconds" and cannot tell held packets from lost ones.
    - With real loss, its own resends replace the held originals, so the release burst comes about one resend timer later. The clock debt and the spin are the same.
    - A 4 s downlink outage should do the same: no acks and no consumed counts arrive, so the link and the ring fill.
    - A client-side stall (PC hitch, loading) of more than about 2 s should also do it, because the clock falls behind while the builder is not running at all.
    - The one unrealistic part of the hold, perfect buffering, matters less than the client's resend behaviour, and does not change the debt.
    - [verify: stays HYPOTHESIS, and plausible from the code: the clock moves only on accepted sends, whatever stops them. The test profile `start=10,length=4,every=30,loss=1` is valid LagProfile syntax (LagProfile.cs:36, Set and Active).]
15. **HYPOTHESIS: what the relay changes.** The relay sets the aftermath, not the trigger.
    - Catch-up ticks make the drain 60/s, so the backlog and the 2x fast-forward last about 10 s.
    - With catch-up off (NHL_DEDICATED_CATCHUP=0), the debt would close at only 30 × 0.034 − 1 = 0.02 s per second, so the spin and the game-side queue would grow for minutes. This is derived, not run.
    - NHL_DEDICATED_RTT_RESEND and NHL_DEDICATED_DUPLICATE affect only how the relay resends to the client. They do not change the client's send clock. They were not set in E3 (the commands in result.md do not set them).
    - [verify: "not set" stays an ASSUMPTION. Neither name appears in result.md or on4.driver.txt, but the relay's inherited environment was not recorded.]

## Fix options

The real fix is in the game. A relay change can only shorten the aftermath.

### Game side

- **G1: clamp the send clock in server mode (recommended).**
  - Wrap sub_825829F0. After the original returns, if dist[0x5E0] is set and uInpNext − now < −2·rate, set uInpNext = now. Or apply the same [now + rate/2, now + 2·rate] clamp the peer path uses (0x82582B9C-0x82582BC8).
  - Effect: after any stall the client skips the input slots it missed. The relay already covered those slots with Empty (repeat), so no stream content changes, only how many inputs are sent.
  - Risk: low. In normal play the clock is never more than 2 rates behind. Patched and unpatched clients send the same wire format.
  - [verify: CORRECTED caveat. G1 cannot stand alone. On a −2 return the original exits before the clock update, and clamping uInpNext to now still gives a delay of 0. So while the ring is full the due check passes on every pass and the spin goes on, for example in a downlink-only outage where the link keeps accepting. G2, or a clamp to now + rate/2, is required with G1.]
- **G2: stop building what the dist cannot take (recommended with G1).**
  - Wrap InputCheck sub_82583C78. With pSend set, the multi flag [0x5E4] clear and the ring full (the same test as 0x82582A3C-0x82582AAC), report "not ready" (10).
  - Effect: the builder never queues inputs the dist rejects, so the game-side backlog cannot form.
  - Risk: low. It acts only when about 62 inputs (about 2.1 s) are unconsumed.
  - With G1 and G2 together, the worst case after an outage is the ring itself: up to 62 inputs, or about 2 s of catch-up.
- **G3 (optional): limit unconsumed inputs to a few hundred ms** (for example 8-10) in the G2 test, so a stale backlog never reaches the relay.
  - Risk: medium. It caps sends whenever the round trip exceeds that limit, so it should be set from measured RTT. It belongs with the clock-sync and time-dilation design (digest-2a), not as a quick fix.
  - [verify: addition. The stock game already has this for peer mode: the window test at 0x82583D8C-0x82583E08, with an RTT-derived window [0x5A8] doubled in server mode, bounded by 'mini'/'maxi' and capped at about 14 inputs. A hook that runs that test when [0x5E0] is set would give G2 and G3 with stock logic. Whether a ~14-input window starves the relay at real RTTs is HYPOTHESIS and needs a run.]
- **G4 (side finding): match the client rate to the relay tick.** 34 ms against 33.33 ms starves about 2% of ticks for every Versus player.
  - Set the dist rate to 33, or have the relay tick at the client's rate.
  - Risk: low to medium, because it changes match speed slightly.

### Relay side

- **R1: fold a Versus backlog.**
  - When a player's queue passes N (for example 8), take all but the newest input in one tick and send that player consumed = n.
  - Their copy then frees n ring slots at once, so the debt is paid in about one tick and the overshoot is at most about one tick's worth of builds. Catch-up ticks, the 2x fast-forward and most of the silence go away.
  - Risks:
    - Versus pads are delta-encoded, so dropped inputs lose their button changes. The loss is the same on every copy (deterministic, not a desync), but buttons can stick. It needs the absolute-pad encoder hook (l5-versus-empty, sub_83145378 with r6 = 1).
    - Sync records inside dropped inputs are lost, and the 2-player checker waits for every slot's record, so it may hang or mis-pair (HYPOTHESIS).
    - Flag transitions inside dropped inputs may be lost (unverified).
    - Player.cs's fold bookkeeping once caused drift (its own comment).
  - Overall risk: medium to high. Without G1 and G2 it treats the symptom.
- **R2: limit or disable catch-up for Versus.** Not recommended: finding 15 predicts a much longer spin.
- **R3: no relay change to the hold model is needed.** LagSim reproduces what a real outage does to the client (finding 14). Do add a `loss=1` outage profile to the test matrix so the claim gets checked.

## Test that shows the fix works

Rig: the E3 setup (scripts\e2e\otp_match.ps1 -Versus, NHL_PROBE=1, NHL_VERSUS_REPEAT=1, relay tick log, LagSim). Run a baseline build and a G1+G2 build, each with:

1. `127.0.0.3,dir=up,start=10,hitch=30:4000` (E3 on4);
2. the same with 2000 and 6000 ms;
3. a real-drop outage: `127.0.0.3,start=10,length=4,every=30,loss=1` (both directions);
4. `dir=down,hitch=30:4000`.

Pass, per hold during play:

- **No silence.** No gap over 1.5 s between slot 1 INPUTDUMP lines except the hold itself.
- **No burst.** Relay `q` for slot 1 stays at or under 62, and catch-up ticks stop within 2.5 s of the release. In samples.csv, both copies are back to 30 rows/s within 2.5 s.
- **No build backlog.** No more than one input with a 6-record sync backlog per hold (the first after the release), instead of the 7-13 seen after each silence today.
- **Clock check.** The inputs sent over the span from hold to resume fall short of span/34 ms by about the hold length, instead of matching it exactly (finding 6).
- **Determinism.** Digests are identical (tools/analysis/digest_compare.py), and 1 s holds behave as in on1.

[verify: two criteria CORRECTED.
- **No build backlog.** The builder still stops about 1.1 s into a hold (finding 8, which G1+G2 does not touch), so even a correct fix produces a backlog of about (hold − 1.1 s) × 3 records/s at the release. That is 6+3 records over 2 inputs for a 4 s hold, and about 3 inputs for a 6 s hold. Pass instead on: no multi-record input other than the first ceil((hold − 1.1 s) × 0.5) after the release, and no run of 6-record inputs after any later silence.
- **Clock check.** The expected shortfall is about (hold − 1.1 s) / 34 ms inputs, not the full hold length.
- **No burst.** `q` at or under 62 does not discriminate, because the baseline already peaks at 61. The catch-up end within 2.5 s is the real test.]

The baseline runs of cases 3 and 4 check finding 14, that real loss reproduces the silence. The runs also need a rebuilt game, which this task did not do.

Analysis commands used, from D:\rinkside-wt\exp\results\e3\<run>:

- slot 1 lines: `grep "INPUTDUMP slot 1" blaze.log` (fields: tick, q, kind, payload; payload byte 1 = tag, bytes 2 = 0x81 marks sync records of 12 B each from byte 8);
- per-0.5 s tick-log counts of `cu`, slot 1 kind 1 and `c`;
- samples.csv max index per second per copy;
- inputs from the last pre-hold input to the first post-silence input, divided into elapsed time.

The image tools are in scratchpad\re (ppc.py dis/callers; work\fieldscan.py scans field offsets).

## What was verified and what was not

- **Verified (data):** the 34.0 ms charge per input across every 4 s hold span; the 2x sim during catch-up; the ~30-input stop during the hold; the ~16 s with no input built; no silence with 1 s holds.
- **Verified (code):** the due check without a ring test; the ring-full rejection before the clock update; no clamp in server mode; the ring freed by consumed counts.
- **Not verified:**
  - where the game-side queue lives and what drains it (finding 4);
  - why building stops at about 30 inputs (finding 8);
  - that real loss, downlink loss and client stalls do the same (finding 14);
  - the catch-up-off prediction (finding 15);
  - the QueueManager cap explanation for off4 (finding 12);
  - that G1, G2 or R1 work: none was built or run.
- **No confirming run.** The logs and code already decide the root cause, so the one allowed two-copy run was not used.

## Assumptions

- Copy 2 = 127.0.0.3 = relay slot 1, as E3 states.
- blaze.log, tick-log unix_ms and samples.csv share one clock. The hold times line up across all three.
- The 6 records per input in the sync tail are attached when the input is built, not when it is sent. The ~16 s backlog after each silence, which lines up with the copy's digest rows over the same span, supports this.
- The [0x5E0] (server) and [0x5E4] (multi) meanings are taken from l5-versus-empty and digest-1b/2a.
- NHL_DEDICATED_RTT_RESEND and NHL_DEDICATED_DUPLICATE were unset in E3.

## Verification (adversarial re-check, 2026-11-04, read-only)

Indexes are 0-based slot 1 INPUTDUMP lines in e3\<run>\blaze.log. Scripts are in scratchpad\re\work\l5-verify.

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 1 | Due-check chain; delay = max(0, uInpNext − now) | CONFIRMED | callers: 0x83145AE4 → 0x8313A970 → 0x8313A65C; sub_83211348 0x8321140C-0x8321141C; InputCheck 0x82583E0C-0x82583E24 |
| 1b | No ring-full test in InputCheck | CONFIRMED (server mode), CORRECTED by omission | The peer-mode window throttle at 0x82583D8C-0x82583E08 is skipped by `bne` at 0x82583D88 when [0x5E0] is set. Window [0x5A8] is set at 0x82583CE0-0x82583D54 |
| 2 | −2 before the clock update; uInpNext += rate; no clamp in server mode | CONFIRMED | 0x82582A3C-0x82582AC8, 0x82582B80-0x82582B98; extra −2 exit at 0x82582AD0-0x82582AE4 |
| 3 | Ring frees only on consumed counts | CONFIRMED | Writes to 0x428/0x420 at 0x82583650, 0x825836FC, 0x82583764. Others are the multi path (0x82583AB0) and the 'clri' reset |
| 4 | Rejected inputs are not lost | CONFIRMED (data); location HYPOTHESIS | 0 tag steps ≠ 2 in on4, off4, on1. vfn 0x1C returns 0 on failure (0x8320EFA4) |
| 5 | Client rate is 34 ms | CONFIRMED | 33.88-34.11 ms per input, both slots, all 4 runs (steady.py) |
| 5b | Starved ticks 2-4 per 5 s | CORRECTED to 1-3 | on1 NETSTATS: received 147-148 per 150 ticks |
| 6 | Span count = span/34 ms; counts level after the silence | CONFIRMED | 590/649/668/565/454 and 744/637/729/735/643 inputs; slot 1 − slot 0 = −1..0 after all 10 silences (cum.py) |
| 7a | Builder stops after ~29 inputs; 30th/31st carry the backlog | CORRECTED to 32 inputs (1.09 s); 33rd/34th | on4 1217-1248 normal; 1249 = 50-82, 1250 = 8C-A0 |
| 7b | ~555 inputs within records AA-0A | CONFIRMED | on4 1283-1838 |
| 7c | 7-13 six-record inputs after each silence = ~16 s of game time | Counts CONFIRMED (13, 13, 10, 7; off4 10, 10); time CORRECTED | ~16 s wall time is ~77 records ≈ 770 A ticks ≈ 26 s of game time (2x for ~8 s of it) |
| 7d | Every on4 4 s hold shows the pattern | CORRECTED | True for holds 2-6. Hold 1 (09:11:15) has no sync records but shows the same silence and span arithmetic |
| 8 | Building stops because the link refuses | HYPOTHESIS (path exists) | pump loop exit at 0x82582C64 leaves 0x210 ≠ 0x214, so InputCheck reports 10. Link window not found |
| 9 | 2x for ~10 s after the hold; q 59-61 | CONFIRMED; q CORRECTED to 58-61 | samples.csv 60 index/s 09:11:49-09:11:59; tick log 30 cu/s |
| 10 | Arithmetic; silence 7.2-8.6 s | Arithmetic CONFIRMED (8.3 predicted, 8.23 observed); range CORRECTED | on4 silences 4.84-8.57 s, off4 8.08-9.86 s |
| 11 | No silence with 1 s holds | CONFIRMED | on1 slot 1 has no gap over 1.5 s anywhere |
| 12 | QueueManager cap explains off4's 3 s freeze | Not checked (HYPOTHESIS) | - |
| 13 | LagSim holds, then delivers in order, drops nothing | CONFIRMED | LagProfile.cs:131-135, LagSim.cs:80-95 |
| 14 | Real loss, downlink loss and stalls do the same | HYPOTHESIS (not refuted) | Test profile syntax valid (LagProfile.cs) |
| 15 | Catch-up-off prediction; RTT_RESEND/DUPLICATE unset | HYPOTHESIS / ASSUMPTION | Neither variable is named in result.md or the driver log |
| G1 | Clamp alone fixes the clock | CORRECTED | Clamping to now still gives delay 0 while the ring rejects with −2, so G2 (or now + rate/2) is mandatory |
| G2/G3 | New ring-full / unconsumed cap | Addition | Stock peer-mode window test 0x82583D8C-0x82583E08 can be reused in server mode |
| T | Test pass criteria | Two CORRECTED, one weak | The ≤1 six-record input and full-hold-length shortfall criteria would fail a correct fix. `q` ≤ 62 does not discriminate |

Not refuted: the root cause. The debit send clock has no floor in server mode, the due check has no ring test in server mode, and the rejected builds are retained. Together they produce the post-release burst, the 2x drain and the silence. No run was made; everything above comes from the image, the relay source and the E3 files.
