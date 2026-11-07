# A1/A2: the observer role (static)

Static reading of the dumped NHL Legacy (Xbox 360) image; nothing was run. Addresses are guest addresses. Confidence per claim: **high** (read in the code), **medium** (inferred from code paths), **low** (a guess). Scratch scripts are in `<scratchpad>/re/work/a1-a2-observer/`, and the verifier's are in `<scratchpad>/re/work/a1-a2-observer-verify/`. This note builds on digest-1b, r8-feeder-seam (r8) and a8-camera-gating (a8) and does not repeat them. "(corrected)" marks a claim the adversarial pass changed; "(added)" marks something it added. See **Verification** at the end.

Names: `gd` = *(0x83BFE99C), the current game +0x20 (sub_82FEC5F8 0x82FEC620-0x82FEC628), one object per match. `setup` = OnlineGame facade +0x24 (setup state +0xA8, GameInterfaceOnline inner state +0xAC). `N` = members whose name does not start with '@'. `P` = the value preset into gd+0xA4. `NIS` = *(0x83D18BE8), `NhlLocal` = *(0x83D18BEC). "Local slot" = byte 0x83D18BF1. "Send" = queue on the 'osdk' stream through 0x83142DB0 (the relay's LobbyMessage).

## Question

For a slotless copy (referee or spectator) that joins as an '@'-named member and plays the input stream:
1. What does sub_83147D98's '@' filter remove from native setup, and what still sees the member?
2. How is gd+0xA4 preset so setup does not fail into state 9, also in a full 12-member lobby where the observer aliases the highest slot?
3. Which per-copy actions must the observer suppress, with exact functions?
4. What must Blaze send the observer so that its setup equals the players'?
5. Where does the observer get its inputs: the r8 feeder, or the stock comm with a receive-only member?

## Answer

- The filter keeps the '@' member out of every native per-match list on the copy that builds them: PlayerSetups, QueueManager queues, router count, ParallelSync and TurnChooser counts, colour/position and guest attributes, multi comm game indices and per-player stats. Still seeing it: comm creation (which must find it), the local-player lookups, its own ConnApi entry, and the Blaze/OSDK/UI layers. (corrected) The filter would hide it from a player's native lists too, but that player's ConnApi table, relay mask and UI would still see it (digest-1b I18), so players must never be told about the observer.
- Preset gd+0xA4 at sub_83214580 entry: P = N+1 when N ≤ 11, P = 12 (local slot 11, an alias) when N = 12. Local slot 12 would make SetLocalSlot write past NhlLocal's 12-entry flag block, and every reader of the slot byte would index its 12-entry table out of range (corrected: the record-init write is erased again, finding 5). The preset fixes only state 0. The observer must also bypass the ConnectionWaiter (state 2), never post or count its own barrier/turn messages, hold setup messages that arrive before their handler exists (and everything after them), relax its own setup timeouts, give itself a valid local side, and, where setup state 5 runs, file each player's Magnum blob under that player's side (finding 8, added).
- Suppress: input build and send (sub_8313A930, which also removes the checker comparison and flag 8), every 'osdk' send (0x83142DB0), own ParallelSync and TurnChooser deliveries (sub_8320FA60, sub_8320FD20), lineup/GameTeam/settings writes (sub_832120B0) and the CreatedPlayer record (sub_83216E30). Own-flag writes then never reach the sim. The phantom valid entry disappears only if records are built from zeroed buffers (the feeder).
- Blaze: the players' ReplicatedGameData unchanged, and the players' roster in the same order with the same names, ids and attributes, plus the observer's own entry. (corrected) 'gsmp' vfn 0x28 is now traced to the current game's vfn 0x30, cached as a 64-bit value. That is the GameId or the shared seed, and on this server the two are equal (finding 19). All other setup data comes from the players over 'osdk'.
- Inputs: the r8 feeder. The stock comm cannot serve Versus/HUT or full lobbies. Only relay-hosted matches can be observed (finding 24, added).

## Findings

**(1) The '@' filter**

1. **What the filter does (high).** sub_83147D98 copies the player list of the game it is given and skips any player whose name starts with '@' (0x83147DDC-0x83147DE4). Seven callers pass the 'gsmp' game. (corrected) sub_8314C778 passes the 'gses' component's game (vfn 0x20 at 0x8314C7B0). Its 8 callers, and what each builds from the filtered list:
   - sub_83214580: the local index gd+0xA4.
   - sub_83214768 (setup state 1): N queues (0x83214820-0x83214830), router+0x4C = N (0x8321483C → 0x8313A6C8), TurnChooser(N) (0x83214870), ParallelSync(N) (0x832148B0).
   - sub_83216400: PlayerSetups.
   - sub_83215810: colour/position assignment (sub_83213330) and its type-1 send (0x8321355C).
   - sub_83215978: Team Play 'P'/'B' attribute fill.
   - sub_83215620 (setup vtable 0x8217D384 vfn 4, the type-1 handler): applies received guest attributes '_GI','O','B','P'.
   - sub_83213C88: the multi comm's ConnApi-to-game-index table.
   - sub_8314C778 (component 'gses'): per-player stats, probably for the game report (medium).
2. **What still sees the member on its own copy.**
   - Comm creation sub_83140A60 finds the local player by name in the *unfiltered* list (0x83140AC8-0x83140B14). If it is absent, setup goes to state 9 (0x83214728-0x83214734). So the observer must be in its own roster (high).
   - Game vfn 0x40 (local player) is dereferenced without a null check in sub_83216400 (0x832164E8) and is also read by sub_83215978, sub_832148F0 and sub_8313F1B8 (report index lookup by name, which finds nothing) (high).
   - Its own ConnApi entry is active in the multi comm table with game index −1 (0x83213DEC-0x83213E5C) (high).
   - 'gsmp' users that do not call the filter: the OSDK/Blaze layer (0x82E64E70-0x82ED9740) and a debug dump (sub_828A5DF8). The Apt lobby UI also sees it (ready checks, side select; digest-1b) (medium).
3. **No local PlayerSetup (high).** sub_83216400 marks a member local only if its 64-bit id equals the local player's (0x83216534). 'O' is read only for that member (0x832131C4-0x832131F0), and the local count (PlayerSetup list vfn 0x18 = 0x8313DF20) counts setups with +0x5C ≠ −1. The observer therefore gets N setups, none local, and its local side/'O'/'P' at setup+0x48/+0x44/+0x4C keep the constructor's −1 (0x83212F78-0x83212F94).

**(2) Presetting the local index**

4. **Preset point (high).** sub_83214580 returns at once when gd+0xA4 ≠ 0 (0x83214594-0x8321459C); otherwise it sets gd+0xA4 = 1 + index, matched by 64-bit id (0x83214694-0x832146A0). sub_832146C0 sends setup to state 9 if gd+0xA4 is still 0 (0x832146F8-0x83214700). Writing P at sub_83214580 entry is enough for state 0, because gd exists then (it is read without a null check). sub_83217878 later calls SetLocalSlot(P−1) (0x832178C4-0x832178D0).
5. **Index 12 is never valid (high).** SetLocalSlot 0x8360D760 copies the old slot's {flags, valid} entry to NhlLocal+0x1C0+8×slot and sets that valid byte (0x8360D774-0x8360D7AC). Slot 12 lands at NhlLocal+0x220/+0x224, past the 12-entry block and inside the local record's pad 0. The slot byte is also read as an unchecked index by the own-flag writers (0x8360D63C, 0x8360E4E4), the QueueManager handler (0x8313E5F4), the drop handler (0x83142494) and the pause front end. Hence P = N+1 for N ≤ 11, and P = 12 (alias of slot 11) for N = 12.
   - (corrected) Record init 0x8360E568 sets valid at rec+0xC+8×slot+4 (0x8360E594-0x8360E5A8), and for slot 12 that is rec+0x70. But both callers erase that byte straight away. sub_8313A500 zeroes all 12 pads after it (0x8313A53C-0x8313A554), and the NIS init zeroes +0x78 (0x8360E734). So that write is not the hazard.
6. **Other state-9 paths the preset does not fix.**
   - **State 2, ConnectionWaiter (high).** sub_83148028 (router+4, created at 0x83140B98) broadcasts {1, gd+0xA4} every second (0x83148120-0x83148190). It finishes when N−1 distinct peers have acked *this* index (handler sub_83147EC8: ack 0x83147F28-0x83147F6C, count 0x83147F84-0x83148018). After 15 s it fails (0x83212524-0x83212534).
     - (corrected) Players ack any index they receive; the handler does not check it (0x83147F1C-0x83147F6C). A non-aliased observer fails because its own broadcast is dropped (finding 16), so nobody hears it.
     - An aliased one passes only while player 12 is still broadcasting.
     - **Fix:** force sub_83148028 to return 1 on the observer.
     - (added) The type-0 handler is registered at comm creation (sub_83147E08 → 0x82A07670). It ignores everything while router+0x4D is set. The setup terminal sets that byte (0x83212B70). After router init (0x83141C4C), only the builder clears it (0x831431AC), just before it re-runs the waiter in play (target QM+0x44−1, 25 s; 0x831431A0-0x831431E4). With the builder muted, the observer neither waits nor acks during play.
   - **Inner state 0 (high).** In non-team modes it completes only when a player's type-1 message sets setup+0x43 (0x83215938-0x8321595C), within 5 s of setup+0xB0 (0x83216C4C-0x83216C6C).
   - **Barriers (high).** ParallelSync waits need count == N within 15 s (0x8320FB74-0x8320FB90). The TurnChooser all-done wait has a 10 s limit (sub_8320FDE8). Club state 4 polls ParallelSync id 3 (0x83217990); states 5 and 6 wait on ids 4 and 5. The observer's clock starts when it arrives, so an early observer can time out while players are still working (medium).
7. **Message delivery race (high for the code, medium for the consequence).** The router dispatch 0x8313D6C0 drops messages while router+0x4C ≤ 0 (until setup state 1). It then calls the handler slot router+0x18+4×type with no null check.
   - **Type 1:** registered when the router is set (0x83212438-0x83212440).
   - **Types 3-6/0xB, 7 and 8:** registered in state 1. (added) So is type 0xA, the ClubSetup handler (sub_83213000 → sub_83211528, 0x83211638).
   - (added) **Type 0:** registered at comm creation in state 0 (0x83147E50). **Type 9**, the chunked-transfer handler sub_8314AC40, is registered at facade creation (sub_8314D3D8, 0x8314D47C).
   - **Type 2:** registered only in inner state 1 (0x83216C08).
   - **Players are safe:** they do not send type 1 before every peer has acked them (state 2), and they do not send type 2 before ParallelSync id 0.
   - **The observer is outside both protocols.** A setup message that reaches it early is either lost (and the barrier then times out) or dereferences a null handler.
   - (added) **Order matters.** Between setup state 1 and inner state 1, type 8 is deliverable but type 2 is not. A player's id-1 post follows its lineup writes. If the observer counted it before the held type-2 writes were applied, it could leave inner state 2 without them. So once one message is held, every later message must queue behind it.
8. **The local side must be valid (medium-high).** With setup+0x48 = −1, these out-of-range reads happen:
   - sub_832148F0 (inner state 2) reads GameTeam for team −1 in OSDK_gameMode 1/4/6 (0x83214E50-0x83214E58). In modes 3/5/0xA it uses the observer's own '_GI' instead (0x83214A9C-0x83214AC0).
   - sub_82C35328 with team −1 takes the source pointer from gd+0x78 and the size from the routing-flag word gd+0x84 (0x82C35328-0x82C35350), so the copy runs far out of range.
   - Setup state 5, gated by (gd+4)+0x34 == 1 (0x832129C4-0x832129D0), does the same in sub_8320F790 (0x8320F81C-0x8320F848) and indexes gd+0x7C+4×side in sub_8320F900 (0x8320F914-0x8320F934).
   - (added) **State 5 is a Magnum blob exchange, and a valid side does not fix it (medium-high).** *(0x83BC7410) is Magnum::MagnumManager (sub_82965660). From the AI/Magnum strings it is probably the adaptive-AI play data (medium); which sim code reads the blobs was not traced. Each blob is up to 0x61A80 bytes, sized up to its last non-zero byte (0x82941CC8).
     - **Load and send.** Blob 0 holds the local user's profile. sub_8320F790 reloads it from default_user when no user is active (0x8320F7F4-0x8320F80C → 0x82961178). It points GameTeam[own side]+0x9668 at blob 0 (0x8320F84C-0x8320F880) and GameTeam[other side]+0x9668 at blob 1. sub_8320F900 then starts sending the own-side blob as a type-9, kind-0 transfer (0x831482C0). The chunk header carries gd+0xA4−1 (sub_8314AD18 → sub_83148398).
     - **Receive.** The receiver sub_8314AC40 writes each sender's chunks into the blob of the side *other than its own*, chosen when a transfer's first chunk arrives (sub_83148310, own side from facade vfn 0x4C = setup+0x48).
     - **Barrier.** On each completed transfer the receiver posts ParallelSync id 5 (0x8314ACE4), and state 6 waits for count == N. That count only comes out right when N = 2, so the gate is probably a 2-player mode; which mode sets it is unknown.
     - **Players are safe; the observer is not.** A player cannot get a peer's chunks before its own sub_8320F790 has run, because the peer sends only after id 4, which needs this player's post (0x832129D4 runs before 0x832129E0). The observer posts nothing, and type 9 always has a handler, so chunks can arrive before its state 5. They would then be written through whatever GameTeam+0x9668 held.
     - **On the observer.** Both players' transfers land in one blob, and the other blob keeps the observer's own profile. It must hold type-9 messages until its state-5 setup has run, zero both blobs there (keeping the pointer writes), and in sub_83148310 pick GameTeam[the sender slot's '_GI' side]+0x9668.
9. **What aliasing (P = 12) adds (medium).** Player 12's lineup codes become local codes on the observer (sub_832122C8 0x8321231C-0x8321238C). Several per-copy paths then treat player 12 as the observer's own player:
   - its settings use local controller blocks 0-7 (index = (code>>8)×8 + controller, 0x8360D5CC-0x8360D5F0);
   - setup state 7 runs local-controller setup for it (sub_83212A88);
   - the stoppage skip actions fire for it (sub_83514A18 → sub_8331E238 at 0x83514BE4; sub_8351CAD0 at 0x8351CB90/0x8351CBBC);
   - sub_8330C9B0 reads player 12's merged 0x10 as "mine" (0x8330CA04-0x8330CA24) and may skip PRE_FACEOFF/STORYTELLER early;
   - in EASHL club setup, sub_832170E0 treats player 12's CreatedPlayer record as its own and skips the remote processing other copies do. (corrected) The test compares the record's slot field, rec+8 (written at 0x83216F6C), with gd+0xA4 (read once at 0x83217174), at 0x83217344 and 0x83217468. The observer would then lack player 12's custom pro.
   - (added) Other own-slot flag readers exist and were not traced: tests of 0x40 at 0x82F768BC and 0x83119E94, and the pause front end (0x829E-0x829F).

   With a free index, none of these fire.

**(3) Per-copy actions to suppress**

10. **Input build and send (high).** The sole driver is sub_8313A930 (caller 0x83145AE4), into builder sub_83142DF0 (r8). Returning from it stops the observer's record, its comm sends and its direct OCUQ pushes.
11. **Checker comparison and resync flag (high).** sub_83141D38 runs sub_831417E0 only when QM+0xD74 == local slot (0x83141D74-0x83141D8C). Its only caller is the builder (0x83142EA8). sub_831417E0 then calls sub_83562650 (0x83141840) and sub_8313AFA8 (0x83141848), which sets own flag 8 and, after the desync limit, 0x10000 (0x8313AFCC, 0x8313AFF8). Muting the builder removes both. With a free index the observer can never be the checker. Keep a guard anyway: sync_vote.cpp already overrides sub_831417E0.
12. **Own-flag writes (high).** 0x8360D630 (set) and 0x8360E4D8 (clear) touch NhlLocal+0x1C0+8×slot only if its valid byte is set (0x8360D64C, 0x8360E4F4), and SetLocalSlot sets it. With the builder muted, these flags never reach any record (r8 #25), so they are inert. To make that independent of the builder hook, clear NhlLocal+0x1C4+8×slot after SetLocalSlot.
13. **ParallelSync (high).** sub_8320FA60 sends and also counts its own post locally (0x8320FA94, 0x8320FAB0). The wait tests count == N per id (0x8320FB74-0x8320FB80). Post sites: ids 0-2 (0x83216C2C, 0x83216B0C, 0x83216A34), id 3 (0x832166F0, 0x832170C0) and id 4 (0x832129E0). (corrected) For id 5, 0x83212460 is only a thunk. Its one caller is the type-9 receive handler (0x8314ACE4), which posts id 5 each time a kind-0 transfer completes (finding 8).
   - An own post would make the observer's count N+1, and the == test can be skipped past.
   - A forwarded post would do the same to the players.
   - Make sub_8320FA60 a no-op on the observer. The observer's counts then come only from the N players.
14. **TurnChooser (high).** The turn counter starts at 1 (sub_8320FC58), +1 per type-7 message (0x8320FD10); everyone is done when it exceeds N (sub_8320FD88). With a local count of 0, sub_83215068 skips the turn wait and lineup writes and goes straight to sub_8320FD20 (0x832151B4 → 0x83215510), which sends and also counts locally (0x8320FD4C, 0x8320FD68).
   - An own increment would let the observer finish a turn early.
   - A forwarded one would end the players' turn order before the last player.
   - Make sub_8320FD20 a no-op on the observer.
15. **Lineup, GameTeam and settings writes (high).** While routing flags are 7 (inner states 1-2, online pauses; r8 #19), writes go to the interceptor sub_832120B0, which sends (0x83212294) and applies locally (0x832122A8).
   - On the observer they come from sub_832148F0, sub_83216060 (only if gd+0xA4 == 1 in team modes, or if the host byte 0x83C172E0 is set otherwise; 0x83216AB8-0x83216AF8) and its pause menu.
   - Make sub_832120B0 a no-op. Keep the receiver sub_832122C8.
   - Skip sub_83216E30 (club state 4): it builds the CreatedPlayer record with slot gd+0xA4 (0x83216F60-0x83216F6C), then sends it, stores it locally and posts id 3 via sub_83216610.
16. **Remaining senders (high).** ConnectionWaiter (0x83147F6C, 0x83148190), type-1 attributes (0x8321355C) and type-9 chunks, whose header carries gd+0xA4−1 (sub_8314AD18 → sub_83148398). Dropping every enqueue at 0x83142DB0 on the observer covers all of them. The relay should also drop anything the observer sends.
17. **Local-slot validity (high).** sub_8313A500 → 0x8360E568 zeroes all 12 valid bytes and sets valid[local slot].
   - It is used for QueueManager decode buffers (0x8313E5B0, 0x8313E5CC), merge temps (0x8313EA80-0x8313EA9C), the drop record (0x8313B1E4) and the builder.
   - NIS copies valid bytes from every record at staging (sub_8360E7D8 0x8360E83C-0x8360E868).
   - So on a stock path a non-player local slot adds a valid entry with zero flags, and AllValidSlotsHave fails (r8 #8). For an aliased slot this begins once player 12 drops.
   - Feeder records built from zeroed buffers carry no such entry. The observer must never post stock-built records.
18. **Presentation lag (medium).** Without local controller codes the observer never requests the stoppage skip (sub_83514A18/sub_8351CAD0 → SitcomData+4/+8 → sub_8330C9B0). It therefore leaves PRE_FACEOFF later than players; the plan's forced SITCOM state at the barrier-exit record is required.

**(4) What Blaze must send**

19. **Seed (medium).**
   - **Match setup:** AD+0xAC (0x83C875B4) comes from type-1 settings +4 (0x828A4960-0x828A4974). Online, inner state 2 sets it to 0 by a local write on every copy (0x83216A78-0x83216A94).
   - **EASHL club:** setup state 4 overwrites it with 'gsmp' vfn 0x28 (0x83217604-0x83217634 → sub_83403378). (added) sub_83403378 also writes the value into type-1 settings +4 (0x834033D8-0x834033E0), so the later match setup keeps it. sub_832170E0 then draws from this LCG (sub_8330C2C0 at 0x8321774C), so club setup must run identically on the observer.
   - **HUT game types:** sub_82FD9A60 writes it at the first faceoff (0x82FD9BC8-0x82FD9C00).
   - **What vfn 0x28 is:** sub_82FCC918 returns it online and a main-RNG draw offline (0x82FCC924-0x82FCC978), which marks it as the shared match seed. The server sets mSharedSeed = gameId (tools/blazeserver/ServerGame.cs).
   - (corrected: component traced, medium-high) 'gsmp' is the 0x38-byte object built by sub_82EB9B28 (vtable 0x820E7340) and registered at 0x82EBB5E4. Its vfn 0x28 = 0x82E64C60 calls the current game's vfn 0x30 and caches the result as 64 bits (std at 0x82E64C9C). With no game, it returns the stale cache.
   - The game's vtable was not traced. A 64-bit value fits GameId (TDF 'GID ', type 0x17 at +0x18 in the member table at 0x83B66588) better than the 32-bit 'SEED' (type 0x15 at +0x2C, 0x83B666BC) (low-medium). Either way, an observer in the same Blaze game gets the same value, and today the two are equal.
20. **Game data read natively (high for the reads, medium for meanings).**
   - Game attributes through sub_83212CB0, keyed by table 0x83AA2068 ('OSDK_gameMode', 'PeriodLength', …).
   - The group-keyed 'I' attribute (sub_83213168).
   - Club attributes and names (sub_832148F0).
   - Game vfn 0x1C → host byte 0x83C172E0 (0x83214704-0x83214720). In 2-player-comm modes the copy holding it writes the type-0 settings (sub_83216060, 0x83216AE8). (corrected) Picking the GameTeam side by host byte (0x83214E14) happens only in OSDK_gameMode 2, an online shootout (attribute 0xE = 'ShootoutGoalieControl'). Modes 1/4/6 use setup+0x48. The observer must not be the platform or topology host.
21. **Roster read natively (high).** The player list in one order, with names (vfn 4), 64-bit ids (vfn 8), guests (vfn 0x28) and attributes '_GI', 'P', 'B'. Slot indices are list positions, and lineup codes carry them (digest-1b C11), so the order must equal the players' (D3).
22. **The observer's own entry (medium-high).**
   - Its name starts with '@'.
   - Its id is unlike every player's; otherwise that player's setup turns local and the observer takes its turn.
   - It carries a valid '_GI' (finding 8).
   - It is not the host.

   Blaze must refuse '@' as the first character of any player name: such a player would vanish from every copy's native lists.

**(5) Input source**

23. **The feeder is the only general route (high).**
   - **Versus/HUT:** the 2-player comm posts "ours" to gd+0xA4−1 and "theirs" to the other slot (0x83210F4C-0x83210F94); for an observer that is slot −1.
   - **Team modes:** the multi comm needs a free relay index below 12 with its own mask bit. The observer's own '@' entry is active with game index −1, so its always-Empty entry holds the start gate shut unless marked inactive. (medium: the gate sub_8320EED0 exempts no index, self included; what NetGameDist reports for the local index was not traced)
   - **Full lobbies:** a 12-member lobby has no free index.
   - Even then the stock decode adds the phantom entry (finding 17).
   - r8's feeder bypasses the QueueManager handler, so its QM+4 and QM+0x3C gates do not apply. A feeder that instead posted type-3 messages into the stock QueueManager would need them and the phantom fix.
24. **The observer still needs 'osdk' (medium).** Both comms open the stream (sub_832114C0 from 0x83213ECC and 0x83213F9C). The multi comm opens it only when gd+0xA4 ≠ 0 (0x83213D30), which the preset satisfies. The relay must forward every player LobbyMessage to the observer, in order, from the first one, and must send it no CombinedInputs. Its NetGameDist input ring then stays empty, and muting the comm receive needs no drain.
    - (added) This needs a relay-hosted match. In peer-hosted Versus/HUT the 'osdk' traffic, including the type-9 Magnum transfers, travels the encrypted peer tunnel (facts.md 3), which a server cannot read. The plan's Versus/HUT-on-relay step comes first.

## Hooks or design for the build

"Obs" means the hook acts only on an observer copy. All targets exist as functions in `generated/default/nhllegacy_init.h`.

| Function | Address | Purpose |
|---|---|---|
| Local-index lookup | sub_83214580 entry | Obs: if gd+0xA4 == 0, write P (N+1, or 12 when N = 12) |
| ConnectionWaiter wait | sub_83148028 | Obs: return 1 at once (no ID broadcast, no 15 s fail) |
| 'osdk' enqueue | 0x83142DB0 | Obs: drop every message (no setup traffic leaves the observer) |
| ParallelSync post | sub_8320FA60 | Obs: return (no send, no own count) |
| TurnChooser done | sub_8320FD20 | Obs: return (no send, no own increment) |
| GameInterface interceptor | sub_832120B0 | Obs: return (no lineup/GameTeam/settings send or local copy) |
| CreatedPlayer build | sub_83216E30 | Obs: return (club state 4; no record, no id-3 post) |
| CreatedPlayer apply | sub_832170E0 | Aliased obs: run with gd+0xA4 = 0, then restore, so every record is processed as remote |
| 'osdk' receive + pump | sub_8320F290, sub_831423A0 | Obs: hold a message while router+0x4C ≤ 0 or its handler slot is null, and queue every later message behind it (finding 7); deliver the held messages in order after each pump |
| Magnum exchange (state 5 only) | sub_8320F790, sub_83148310, type-9 delivery | Obs (added): hold type-9 messages until sub_8320F790 has run, then zero both MagnumManager blobs (keep its pointer writes); in sub_83148310 use GameTeam[side of the sender slot]+0x9668, not "the other side" (finding 8) |
| Setup timeouts | sub_832169B8 (setup+0xB0), sub_8320FAD0 / sub_8320FBB8 (PS+4×(id+7)), sub_8320FDE8 | Obs: keep the start times fresh while waiting; enforce one host-side deadline instead |
| Local side | setup+0x48 after sub_83216400 | Obs: set to the side of its '_GI' (never −1) |
| Input driver | sub_8313A930 | Obs: return (no build, send, direct push or checker; r8) |
| Checker comparison | sub_831417E0 | Obs: return. Merge with the existing override in src/online/sync_vote.cpp |
| Own-flag gate | NhlLocal+0x1C4+8×slot after 0x832178D0 | Obs: write 0 so 0x8360D630/0x8360E4D8 skip |
| Presentation skip check | sub_8330C9B0 | Aliased obs: drop the local-slot 0x10 test (0x8330CA04-0x8330CA24) |
| Merge, comm receive | sub_8313EA38, sub_83210B60, sub_83210EE8 | Feeder takeover as in r8 |
| Camera | NHLCameras +0x1BC | Keep out of {5, 0xB} (a8) |

Server side:
- **Blaze:** an observer collection. Each observer gets its own NotifyGameSetup with the players' ReplicatedGameData unchanged, and a roster made of the players (same order, names, ids, attributes) plus itself (finding 22). Players never receive NotifyPlayerJoining or NotifyPlayerRemoved for it.
- **Relay:** forward all LobbyMessages to the observer from the start (or replay the log), drop the observer's own messages, and send it no CombinedInputs.
- (added) **Blaze fences:** the observer's client still runs the stock front end. Its game-mutating RPCs (facts.md 14) and its game report (from the 'gses' stats path, sub_8314C778) must be ignored, as the plan's observer collection specifies.

## Open questions for runtime experiments

1. **Roster order (D3).** Is the observer's filtered list order equal to every player's? Log names by index after sub_83216400 on all copies.
2. **13-member roster (A2-12).** Does the client's Blaze game accept 13 members? What are ConnApi capacity (+0x390), 'self' and 'mplr' (12/13)? Is NetGameDistMultiSetup safe there, given that the multi comm reads only ConnApi clients 0-11?
3. **Seed.** Is 'gsmp' vfn 0x28 the GameId or mSharedSeed? On this server they are equal, so one test build must set mSharedSeed ≠ (uint)gameId. Then log vfn 0x28 and AD+0xAC after setup on players and observer.
4. **Setup state 5 (Magnum).** Which modes set (gd+4)+0x34 = 1? With the two Magnum hooks, compare both GameTeam+0x9668 blobs, byte for byte up to 0x61A80, on players and observer. Do the stale bytes past a sender's length differ even between players?
5. **Host flag.** Is game vfn 0x1C the host test, and is byte 0x83C172E0 0 on the observer?
6. **Held messages.** How many setup messages does an observer hold (by type), and does it then pass every barrier with count N, including Versus inner state 0?
7. **Aliased observer.** With the two aliasing hooks, do sub_8330C9B0, the skip actions and club custom pros match the players? Do local controller blocks 0-7 stay untouched by the observer's own pads and front end?
8. **Facade timer.** (corrected) The 2-minute check in sub_8314BBF8 (0x8314BE6C-0x8314BED8) fires on every copy 2 min after the facade is created (facade+0xF4, 0x83146C54). It does not depend on the ConnectionWaiter, and it calls 'pcmg' vfn 0x20 → sub_8257C318 (ConnApi client housekeeping). Does that touch the observer's link?

## Assumptions

- The image is a title-screen dump. Object layouts (gd, setup, router, TurnChooser, ParallelSync) come from constructors and their uses, not from runtime values.
- The observer runs stock online setup, then the r8 feeder from StartMatch. The host knows N (from the relay or Blaze) before setup state 0.
- The relay preserves each sender's message order and delivers every player's setup messages to the observer.
- "Probably for the game report" (sub_8314C778, sub_8313F1B8) and "host test" (game vfn 0x1C) are readings of usage only.
- (corrected) The 'gsmp' component's vtable is traced, but the game's vfn 0x30 is not. The GameId reading rests on the 64-bit cache and on TDF type codes inferred from field alignment.
- That (gd+4)+0x34 marks a 2-player mode is inferred from the id-5 arithmetic only.
- The presentation consequences in findings 9 and 18 are assumed to stay out of sim state until faceoff (F2, A5 test this).

## Verification

An adversarial re-check against the image with the helper. Each row covers one finding (or the named section).

| Claim | Verdict | Evidence |
|---|---|---|
| 1 | CORRECTED | Filter has 8 callers, '@' test at 0x83147DE0. sub_8314C778 filters the 'gses' game's list (vfn 0x20 at 0x8314C7B0), not the 'gsmp' one |
| 2 | CONFIRMED | Name match on the unfiltered vfn 0x3C list (0x83140AC8-0x83140B14), state 9 at 0x83214734. vfn 0x40 is used unchecked at 0x832164E8. Table loop at 0x83213DEC-0x83213E5C |
| 3 | CONFIRMED | isLocal from the cmpd at 0x83216534. 'O'/side/'P' are stored only when local and not a guest (0x832131C4-0x83213204). Count fn 0x8313DF20 is vfn 0x18 of vtable 0x82167B00. Ctor sets −1 at 0x83212F78-0x83212F94 |
| 4 | CONFIRMED | Early return at 0x8321459C, store at 0x832146A0, state-9 test at 0x83214700, SetLocalSlot(gd+0xA4−1) at 0x832178CC |
| 5 | CORRECTED | Conclusion holds. The rec+0x70 write is erased by the pad memset (0x8313A548 → 0x8360BBD8) and the NIS init (0x8360E734). The real overrun is SetLocalSlot at NhlLocal+0x220 |
| 6 | CORRECTED | Ack branch (0x83147F20-0x83147F6C) does not check the index. Target is (signed byte router+0x4C)−1, 15 s at 0x8321250C. Added the router+0x4D gate and the in-play waiter at 0x831431A0 |
| 7 | CORRECTED | Dispatch 0x8313D6C0 has no null check. Added registrations: type 0 (0x83147E50), 9 (0x8314D47C), 0xA (0x83211638). Added the in-order hold |
| 8 | CORRECTED | Out-of-range reads confirmed (0x82C35348/0x82C3534C index gd by 5×type+team). Added the Magnum exchange: 0x8320F84C-0x8320F8D8, receive buffer chosen at 0x83148334-0x8314837C, id-5 post at 0x8314ACE4 |
| 9 | CORRECTED | Code conversion at 0x83212330-0x8321238C and NIS index at 0x8360D5CC confirmed. The CreatedPlayer slot is rec+8 (0x83216F6C), compared via r31 = rec+4 |
| 10 | CONFIRMED | sub_8313A930 is called only from 0x83145AE4 and calls OCUQ+4 → 0x831434A4 → sub_83142DF0 |
| 11 | CONFIRMED | 0x83141D74-0x83141D8C; sub_83141D38's only caller is 0x83142EA8; flag 8 at 0x8313AFCC, 0x10000 at 0x8313AFF8; sync_vote.cpp overrides sub_831417E0 |
| 12 | CONFIRMED | Valid-byte gates at 0x8360D64C and 0x8360E4F4. The only direct NhlLocal+0x1C0 users are these plus the clear-all 0x8360E518 |
| 13 | CORRECTED | Post/count at 0x8320FA94/0x8320FAB0, == test at 0x8320FB7C. id 5: 0x83212458 is a thunk whose one caller is 0x8314ACE4 |
| 14 | CONFIRMED | Ctor counter = 1 (0x8320FC80), handler +1 (vtable 0x8217D240 vfn 4 = 0x8320FD10), done = counter > N (0x8320FDBC-0x8320FDCC), local count 0 → 0x83215510 |
| 15 | CONFIRMED | Interceptor vtable 0x8217D324 vfn 4 = sub_832120B0: send at 0x83212294, local at 0x832122A8. Settings condition at 0x83216AB8-0x83216AF8 |
| 16 | CONFIRMED | 0x83142DB0 has exactly 8 callers (the 7 listed senders plus CreatedPlayer 0x832166B0). The builder enqueues inline and is muted separately |
| 17 | CONFIRMED | sub_8313A500 callers as listed. Staging copies 12 flags+valid at 0x8360E83C-0x8360E868. AllValidSlotsHave is 0x8360DAD8 |
| 18 | UNVERIFIABLE | Presentation timing; not re-derived here (medium in the note) |
| 19 | CORRECTED | Settings→AD copy at 0x828A4960-0x828A4974, zero at 0x83216A80. 'gsmp' traced: vtable 0x820E7340, vfn 0x28 = 0x82E64C60 → game vfn 0x30, 64-bit. sub_83403378 also writes settings+4. Game vfn 0x30 not traced |
| 20 | CORRECTED | Key table 0x83AA2068 confirmed. The host-byte side pick (0x83214E14) is the mode-2 branch (0x83214968 → 0x83214DFC); modes 1/4/6 read setup+0x48 at 0x83214E50 |
| 21 | CONFIRMED | Same vfns (4, 8, 0x28, 0x44/0x1C) in sub_83216400 and sub_83213168. Order dependence follows from 0x832146A0 and digest-1b C11 |
| 22 | CONFIRMED | Id rule from 0x83216534/0x83215714. '_GI' needed by the mode 3/5/0xA path (0x83214A9C-0x83214AC0). Host byte from vfn 0x1C at 0x83214720 |
| 23 | CORRECTED | 2-player posts at 0x83210F64/0x83210F94 confirmed. The self-entry gate effect is downgraded to medium (sub_8320EED0 has no self exemption; DirtySDK local-index kind not traced) |
| 24 | CORRECTED | sub_832114C0 callers 0x83213ECC/0x83213F9C, multi comm gated at 0x83213D30. Added the relay-hosted precondition (facts.md 3) |
| Answer | CORRECTED | Follows rows 1, 5, 8, 19 and 24 |
| Hooks: ConnectionWaiter | CONFIRMED | Returning 1 skips only the cleanup sub_83144FD8, which frees an array that is never allocated on this path |
| Hooks: Magnum | CORRECTED | Added; see row 8 |
| Hooks: receive hold | CORRECTED | In-order requirement added (row 7) |
| Hooks: camera | CONFIRMED | a8 findings 2 and 14: +0x1BC is NHLCameras' requested id (vfn 0x1E8) |
| Open question 8 | CORRECTED | Timer starts at facade creation (0x83146C54 stores facade+0xF4; 0x8314BE80-0x8314BE94 compares with 0x1D4C0) |
| Assumption: gsmp vtable | CORRECTED | Component traced; the game's vfn 0x30 remains open |
