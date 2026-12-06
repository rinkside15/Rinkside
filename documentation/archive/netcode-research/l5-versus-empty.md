# L5: Versus and HUT on the relay without freezes

Status: not independently verified. This note was the research stage of the versus-relay track; that track's reviewer checked the patch built from it, not every claim here.

A static reading of the dumped NHL Legacy (Xbox 360) image; nothing was run. Addresses are guest addresses. Earlier notes (digest-1b inputs, r8-feeder-seam) are taken as settled unless a finding says otherwise.

Confidence: **high** = read directly in the code; **medium** = inferred from code paths; **low** = a guess.

## Question

Online Versus (OSDK mode 1) and HUT (mode 6) use the 2-player comm, where an Empty entry is dropped and the merge waits, so one late player freezes both. Team modes use the multi comm, where Empty repeats the last input after a start gate.

- **(a)** Where the 2-player comm handles Empty, and exactly what the multi comm does instead: saved wire bytes, start gate, consumed count.
- **(b)** The smallest client patch that makes the 2-player comm repeat on Empty identically on both copies, including the late player's own copy through the consumed count. Compare with routing modes 1 and 6 through the multi comm.
- **(c)** What else in 2-player play depends on the waiting: the checker, the rewind (flag 8), sync records, the pause, ParallelSync.
- **(d)** How the relay (tools/zamboni/ZamboniDedicated) treats Versus today, and what must change there.

## Answer

- The 2-player query sub_825831F0 throws the entry kinds away. Empty from the relay and the late player's own consumed-0 entry both come back as length 0, which the QueueManager ignores. This happens on the relay too, so relay-hosted Versus today still freezes both screens on one late input.
- The multi comm does three things. It saves each kind-2/3 entry's wire bytes per relay index. It opens a start gate once every active index has sent a non-Empty entry since StartMatch. After that it re-posts the saved bytes on Empty. The local index goes through the same loop, so a consumed count of 0 repeats the late player's own last input on their own copy.
- Smallest patch: replace sub_825831F0 (it has one caller) with a version that calls sub_82583288 itself, keeps the kinds, and applies the multi comm's save, gate and repeat rules to "ours" and "theirs". Clear that state in the comm reset sub_8320F170. The patch does nothing in peer mode or in team modes.
- Routing modes 1 and 6 through the multi comm is larger and riskier. Its sends are Supersedable and the relay folds them, which loses Versus's delta-encoded pad changes. It also needs a topology signal before the comm is built.
- Nothing else depends on the waiting for correctness: repeated sync tails are deduplicated, repeated pads are idempotent, and the rewind latch and flag barriers see the same records on both copies. What changes is behaviour: no stall for a late opponent, a lagger's last input repeats, and catch-up ticks start to work.
- The relay needs no change to its Empty logic. Blaze must route mode 6 as well, and must never pair a patched client with an unpatched one.

## Findings

### (a) Empty in the two comms

1. **Comm choice (high).** sub_8313D5E0 tests the mode at 0x8313D610 (sub_8313D450 on 0x83C172E0).
   - Modes 3/5/7/8/9/10 get the multi comm, sub_83213C88, with vtable 0x8217D288: +0x10 reset sub_83210B10, +0x18 receive sub_83210B60, +0x1C send sub_8320EE28.
   - Every other mode, including 1 and 6, gets the 2-player comm, sub_83213F48, with vtable 0x8217D2DC: +0x10 the base reset sub_8320F170, +0x18 sub_83210EE8, +0x1C sub_8320EF50.
   - The encoder's absolute-pad flag uses the same predicate (0x8313D4A8 tail-calls sub_8313D450), so in stock "team mode" and "multi comm" always coincide.
2. **Query and consumed count (high).** sub_82583288 parses one CombinedInputs packet into kind, length and bytes per dist index.
   - **Server mode.** dist+0x5E0 is set on the first packet of type 4 or 0xA (0x825848AC-0x825848C0). In server mode the consumed count is byte 0 of the packet (0x825833AC-0x825833D4). In peer mode it is fixed at 1, and the query waits for a local input (0x82583318-0x82583364).
   - **Remote entries.** The kind nibble is stored at 0x825835A4. A length is kept only for kinds 2/3 (0x825835A8-0x825835C4); other kinds get length 0. An index missing from the roster mask gets kind 5 and its length is never written (0x825834FC-0x82583504).
   - **Local entry, consumed n ≥ 1.** The local entry is the send-ring entry n−1 places on, with its stored kind byte and bytes (0x82583628-0x825836C8). The 2-player send stores kind 2 (sub_82583778, 0x825837A0-0x825837A8).
   - **Local entry, consumed 0.** It gets kind 1 and length 0. The ring offset steps back one, so the same input is offered again on the next packet (0x825836CC-0x8258370C).
3. **2-player comm (high).** sub_825831F0 behaves as follows:
   - it returns −4 unless iCount is 2 (0x82583214);
   - it lays out ours/theirs by the dist local index, which is 0 on both copies (digest-1b);
   - it calls the parser at 0x82583250 and returns only the two lengths, so the kinds array is lost with its stack frame.

   sub_83210EE8 then posts both entries as type 3, whatever their length:
   - ours to gd+0xA4−1 (0x83210F4C-0x83210F64), theirs to the other slot (0x83210F88-0x83210F94);
   - at most 2 packets per poll (0x83210FA8).

   The QueueManager handler drops lengths ≤ 1 (0x8313E59C-0x8313E5A4). So a relay Empty ("theirs") and a consumed count of 0 ("ours") both post nothing. A kind-5 entry posts an uninitialised length.
4. **Multi comm (high).** sub_83210B60 reads up to 30 packets per poll (0x83210D60). While the gate byte comm+0xCC0 is 0, it is recomputed before the entries are handled (0x83210BE4-0x83210C00).
   - **Gate.** sub_8320EED0 sets a per-index latch at comm+0x30+0x104·i for any kind other than 1 on an active index (0x8320EEF8-0x8320EF10). The gate opens when every active index is latched.
   - **Per active index:**
     - kinds 2/3 save the wire bytes at comm+0x31+0x104·i, with the length at comm+0x130+0x104·i (0x83210CCC-0x83210CE0);
     - kind 1 copies the saved bytes back (0x83210CE8-0x83210CFC);
     - once the gate is open, a kind 2/3 entry with length 0 is treated as kind 1 (0x83210C34-0x83210C74);
     - kinds 4/5 post a type-6 drop on every poll (0x83210CA0-0x83210CC4);
     - a type-3 post happens only while the gate is open (0x83210D04-0x83210D3C).
   - **Local index.** It is in the same loop, so a consumed count of 0 repeats the copy's own last input.
   - **Reset.** sub_83210B10 clears the saved bytes, latches and gate (0x83210B30-0x83210B50). It then runs the base reset: NetGameDistInputClear, then 'lrcv'/'lsnd', which sends Readiness (0x8320F190-0x8320F1C0).
5. **What the gate is for (medium).** Once it is open, every relay tick posts exactly one entry per slot on every copy, so the per-slot queues stay level and merged record k is relay tick k. Without the gate, the slot whose first input came first keeps a permanent queue lead equal to the start skew. That is extra input delay for that player for the whole match.
6. **Relay Versus today (high).** With the stock 2-player comm, the relay's Empty is dropped on both copies: on the punctual copy as "theirs", on the late player's own copy as "ours" with consumed 0. Both merges wait for the late input.
   - **Catch-up (medium).** A catch-up tick only moves the backlog from the relay into the QueueManager queue. Records still pair input k with input k, so catch-up does nothing for Versus.
   - **Stale comments.** The comments at GameManager.cs:182-188 (IsVersus) and tools/zamboni/README.md ("a lagging player falls behind on their own screen only") do not hold for this comm.
   - **The d04f0d6 revert.** Relay Versus had the same freezes as peer Versus, plus a hop and a tick wait. That fits the revert, together with the late-input bug fixed in ba18e4c.

### (b) The patch, and the multi-comm alternative

7. **Patch (high for the mechanics).** Replace sub_825831F0 (sole caller 0x83210F20). If dist+0x5E0 is 0 (peer mode), call the original. Otherwise:
   - call sub_82583288 with its own kinds/bufs/lens arrays, lengths zeroed first, laid out as the original does;
   - latch each of ours/theirs on any kind other than 1, and open the gate once both are latched;
   - for each entry: kind 2/3 with length > 0 saves the bytes; kind 1 (or 2/3 with length 0 once the gate is open) copies the saved bytes and length into the caller's buffer; anything else gets length 0;
   - while the gate is shut, return length 0 for both entries;
   - return the lengths as before.

   The stock sub_83210EE8 then posts exactly as today. Saved bytes must be ≤ 0xFC; the caller's buffers hold 0x100 bytes each (ours at r1+128, theirs at r1+384, and __savegprlr_27 keeps r27-r31 and LR from r1+640: an earlier note said 0x130 for theirs, which ran into the saved registers). Wrap sub_8320F170 to clear the state.

   As built (src/online/versus_repeat.cpp), the hook's own frame and zeroed lengths now run in every 2-player game, peer-hosted included, and only the repeat rules wait for NHL_VERSUS_REPEAT=1 and dist+0x5E0. It also runs the parser's empty-ring receive (sub_825844A0) itself, so it sees the packet the parser reads, and an input that would copy more than 0x100 bytes into either buffer, or a negative length (a packet shorter than its header, or a relay-chosen own send of size 0), is posted empty with a log line. It is the 2-player comm's StartMatch reset and is also called by sub_83210B10, which is harmless.
8. **Why both copies agree (high for each step; the start alignment is medium).** For a slot X on relay tick t:
   - X's own copy gets kind 1 exactly when the relay took nothing of X that tick (consumed 0). Otherwise it gets the stored kind 2.
   - The other copy gets the nibble the relay wrote for X: 1 when TakeInputForTick found nothing (Player.cs:75-80).
   - The bytes are the same: the relay forwards payloads untouched (Player.EnqueueInput, CombinedInputSubPacket.Encode), and X's own copy reads them from its send ring.
   - Both copies reset at their StartMatch before any CombinedInputs exists. 'lrcv' is set only by that reset (0x8320F1A4). The other control calls are 'lsnd' 0 in the comm teardown (0x8320F1D8) and a different selector inside the multi send (0x82583C3C). The relay broadcasts Readiness only when every player is ready (Dedicated.cs:501), and ticks only after a first input (Dedicated.cs:689).
9. **Delta pads (high).** Versus pads are sent as field deltas against the sender's previous record. A pad is sent absolute only in team mode or when its position is newly masked (sub_83145378, 0x8314543C-0x8314544C).
   - **Repeats are idempotent.** A repeat carries the same sequence byte, so the unpack copies every pad from the previous state and leaves that state untouched (sub_83145230, 0x8314528C-0x831452C4).
   - **Pre-gate drops.** Records dropped before the gate lose their field changes, on every copy alike. Stock already does this at the start:
     - the builder encodes, and so moves the baseline QM+0xA0, at 0x831430A8, before the SetupIDs send gate (0x83143190-0x831431F8);
     - the first record actually sent has sequence 0 (QM+0x48 zeroed at 0x83143908), which equals the zeroed previous state's, so its pads are discarded too.
   - **After the gate.** Nothing is dropped. The 2-player send is always kind 2, and the relay folds only kind 3 (Player.cs:62).
10. **Multi comm for modes 1 and 6 (medium).** Only the call at 0x8313D610 could be patched. sub_8313D450 itself also drives setup (sub_83213330, sub_83215810, sub_832169B8, sub_83217B40), the drop handler (0x831426A8, 0x83142A38), the merge (0x8313EBA8) and the encoder. The costs are:
    - **Folding.** The multi send turns builder type 4 (no sync tail, 0x831431FC-0x83143218) into kind 3 (0x8320EE38-0x8320EE6C). The relay folds kind 3 under a backlog, and with delta pads a folded record's field changes are lost on every copy (for example, a button release, so the button stays pressed). The encoder would have to be forced absolute as well.
    - **Topology.** The comm is built in setup state 0, before dist+0x5E0 exists, so peer-hosted games need a separate relay signal to stay stock.
    - **Untested paths.** The ConnApi table and MultiSetup are untested with 2 players.

    The gains are stock drops for kinds 4/5 and 30 packets per poll. Prefer the patch in finding 7.

### (c) What else depends on the waiting

11. **Checker and sync records (high).** The QueueManager handler pushes a received sync tail into the ring only on the checker, and not while bit 8 is set (0x8313E5E8-0x8313E6B0). sub_832107D8 skips a tail whose last game time equals the stored last time for that slot (0x8321084C-0x83210854; written by sub_8320EA38 at 0x8320EB5C), so a repeated record's tail is ignored. The compare waits until every present slot's record is in (sub_8320E8C0 returns 0), whatever the merge timing.
12. **Rewind, flag 8 (high).**
    - **Raise.** sub_8313AFA8 sets the copy's own bit 8 (0x8313AFCC), counts QM+0xD98, and sets 0x10000 at the limit (0x8313AFF8).
    - **Fire.** UIN_CheckForResync, sub_835128C0, fires SITCOM_Resynch once per run of records with bit 8 (latch 0x83CC75C8, 0x83512924-0x835129B8).
    - **Repeats.** A repeat copies the slot's latest record, so it can lengthen a run but never start a new one.
13. **Flag barriers and the pause (medium; bit meanings partly inferred).** The barriers involved:
    - **SYNCHING:** All 0x10 at 0x8330D300.
    - **Pause classes** (vtables 0x8204DB54-0x8204DC34):
      - LimitedPause's slot-1 method sub_829EDF30 runs the pause timer and sets the copy's own bit 4 (0x829EDF7C);
      - the timer sub_829EC090 sets own 0x4000 when time is up (0x829EC0F8), and sub_829EE838 tests All 0x4000 (0x829EE87C);
      - StandardPause's flow sub_829EF0F8 moves on from the paused state (game+0x2C == 3) only on All 4 (0x829EF1FC), by writing the next state to game+0x30 (0x829EF2A4).
    - **Mutual quit:** 0x20000/0x40000 in sub_829EEDB8.

    All of them read merged records. A repeat carries the late player's previous flags, so an All-barrier waits for the real flag, and an Any-test sees an old flag a few records longer, identically on both copies.

    Pause-time lineup and strategy writes apply on receipt (r8 verification rows 19-20). On the relay a player's LobbyMessage is forwarded on receipt, while their later inputs wait for a tick (Dedicated.cs LobbyMessage case, EnqueueInput), so a resume record built from their real flags cannot overtake those writes.
14. **ParallelSync and SetupIDs (high).** Every ParallelSync post and wait is in setup (sub_832169B8, sub_832129A0, sub_83216610, sub_83216E30), carried over 'osdk' as relay LobbyMessages. The SetupIDs exchange (sub_83148028: type 0, resent every 1 s, 25 s timeout) only gates each copy's first input send (0x831431C0). Neither touches the Empty rule.
15. **What does change (high for the mechanisms).**
    - **Merge stall.** It fires 2.5 s after the last merge (QM+0xD90), once per match (QM+0xD94; 0x8313ECD8-0x8313EDA0). With the patch it no longer fires for a late opponent, only when no CombinedInputs arrive at all.
    - **Silent player.** Their last pads and flags repeat until they return, or until the relay's 5 s stall or silence kick (Dedicated.cs:50, 84) ends the match.
    - **Render lag.** sub_8313B018 (0x8313E710; recomputed every 15 checker-slot inputs, 0x8313B0DC-0x8313B1A4) now measures relay cadence. This is display only.
    - **Catch-up.** Catch-up ticks now add merged records, as in team modes.
    - **Post-game and disconnect waits.** PostGamePause's sub_829F10D8 (up to 15 s) and DisconnectPause's sub_829F1918 (up to 30 s) pump with sub_83145B10, which does not build inputs (that is sub_83145AA0 → sub_8313A930). While one copy waits, the other now ticks on that player's last input. Both waits are entered from merged flags.
16. **0x40 position release (medium).** It is Versus-only (the mode == 1 test at 0x83142E88). A repeated byte1 0x40 with the same mask makes sub_8314B270 write the same codes again, which changes nothing.
17. **Tag risk on the relay (medium).** The 2-player check compares the tag byte, which is a per-copy frame counter (sub_83210970: ring+0x3C0C, 0x8321098C, 0x83210A5C-0x83210A64). Relay team play logged tag-only differences after hitches (SyncVote.cs header). For 2 players src/online/sync_vote.cpp keeps the game's check, so each such difference would count as a desync and rewind.

### (d) Relay and Blaze

18. **Relay today (high).**
    - **Ticks.** BuildAndSendCombinedInputs (Dedicated.cs:685-727) substitutes Empty for a player with nothing pending, sends each recipient its own consumed count, and gives Versus one entry. It never waits; it pauses after 4 empty ticks (Dedicated.cs:46).
    - **Head-to-head.** When a player leaves a running head-to-head match, ticks and roster updates stop (Dedicated.cs:611-616, 687, 731). The left-alone copy used to crash on the kind-5 uninitialised length (finding 3); the patch writes 0 there.
    - **Catch-up and vote.** Catch-up runs above a backlog of 4 (Dedicated.cs:104, 729). The sync vote needs 3 players (SyncVote.cs:66).
19. **Blaze today (high).** IsVersus (GameManager.cs:187) sends mode "1" with ≤ 2 slots to a dedicated server when VersusOnGameServer is on, for both matchmaking (TopologyFor) and CreateGame (GameManager.cs:681). Mode "6" (HUT) is never routed there.
20. **Required changes.**
    - Ship the client patch first.
    - Make IsVersus accept mode "6" as well.
    - Never seat patched and unpatched copies in one relay 2-player game: their Empty rules differ, so they desync at the first late input. Change the game protocol version string the patched client sends (JoinGame rejects mismatches, GameManager.cs:274) and add it to the matchmaking grouping.
    - Keep the head-to-head end rule.

    Nothing in the tick or Empty code has to change. Optionally, use a shorter silence kick for head-to-head, since a silent player's last input now repeats until the kick.

## Hooks or design for the build

Wrap guest functions as src/online/sync_vote.cpp does (REX_FUNC plus __imp__).

| Hook | Address | Purpose |
|---|---|---|
| NetGameDistInputQuery | sub_825831F0 (caller 0x83210F20) | Finding 7: kinds kept; save, gate and repeat for ours/theirs; length 0 for kinds 4/5; peer mode passed through. |
| Base comm reset | sub_8320F170 | Clear saved bytes, latches and gate at StartMatch. |
| Encoder (optional) | sub_83145378 (caller 0x831430A8) | Set r6 = 1 in 2-player relay games (absolute pads), so no future drop or fold can lose a field. Roughly 70 B more per record (estimate). |
| Sync compare (optional, existing hook) | sub_8320E8C0 | With 2 players, treat a result whose state and game time agree (tag only) as a match, if open question 3 confirms tag drift. |
| Log (rig) | sub_8313E540 | Per slot and tick: posted length, repeat or real, gate tick. Both copies must log the same sequence. |

The hook state is one gate byte, two latches and two saved buffers of 0xFC bytes plus lengths, all host-side. There is one comm at a time.

Rig test: scripts/e2e/online_local.ps1 with 2 copies on a local relay (VersusOnGameServer on), NHL_DEDICATED_LAG spikes, a pause, a period end. Pass if:
- neither screen freezes during spikes on the other copy;
- the sync-check log shows 0 differing records;
- both copies' gate tick and post sequences match.

## Open questions for runtime

1. With the patch, do 2-player relay matches stay in step through LagSim spikes, catch-up ticks, a pause with a lineup change, and a rewind?
2. How many relay ticks apart do the two first inputs arrive, and how many records does the gate drop?
3. Do 2-player relay matches show tag-only sync mismatches (finding 17)?
4. What standing relay backlog (NETSTATS "queued inputs") does a Versus client settle at? Client input pacing against the 33.3 ms tick decides the steady input delay.
5. Which pause class does online Versus use, and does the 200-pump routing tail after a pause (r8 verification row 19) send writes during play? Those apply on receipt, and repeats let copies sit further apart in records.
6. What values do QM+4 and QM+0x3C hold during play? They gate pushes on each copy separately.
7. Does the 2-packets-per-poll limit (0x83210FA8) slow catch-up after a hitch?
8. What does ICommUtil vfn 0x18(0) on the merge stall do?

## Assumptions

- This is a title-screen dump. Runtime values (dist local index 0 on both 2-player copies, QM gates) come from code paths and digest-1b.
- The in-memory mode at 0x83C172E0+4 equals the OSDK_gameMode attribute, with Versus = 1 and HUT = 6 (inferred in digest-1b).
- The relay delivers every CombinedInputs to each copy in order (reliable go-back-N) and forwards payloads unchanged.
- The pause flag meanings (4 = in the pause menu or resume, 0x4000 = pause time up) come from where they are set and tested, not from screens.
- StartMatch reaches the comm's vfn 0x10 once per match (r8 finding 21). Nothing else calls sub_8320F170 during play.
