# Observer v1: a hidden copy that plays a relay-hosted Team Play match from the relay's input stream

Spec for three parallel implementers (Blaze, relay, game) and the rig test. Built on a1-a2-observer-role (a1), r8-feeder-seam (r8), a8-camera-gating (a8), f5-forced-faceoff-join (f5), digest-1b (d1b) and E2 (`D:\rinkside-wt\exp\results\e2\result.md`). Claims are **CONFIRMED** (code read in this repo, or a verified note finding) or **HYPOTHESIS** (to be shown by the test). Nothing here has run.

## 1. Scope

- **v1 goal:** in a relay-hosted Online Team Play match, an observer copy (rendering on) joins as an '@' member, gets every slot's confirmed input from the relay, sends nothing, and keeps probe digests equal to the players'. The players' experience is unchanged.
- **Out of v1:** headless, mid-match join (A3), spectator camera (S3), Versus/HUT observers, full 12-member lobbies (A2-12, the aliased index), the online pause menu, match end. See section 9.
- **Default off everywhere:**
  - Blaze without `ObserverKey` refuses '@' logins (`RejectReservedNames`, CONFIRMED: AuthenticationComponent.cs).
  - The relay without `NHL_DEDICATED_OBSERVER_KEY` opens no TCP port.
  - The game without `NHL_OBSERVER=1` installs only call-through hooks.

## 2. Interfaces at a glance

| Item | Value |
|---|---|
| Blaze config (`zamboni-config.yml`) | `ObserverKey: <secret>` (empty = observers off) |
| Relay env | `NHL_DEDICATED_OBSERVER_KEY=<same secret>`. The local provider runs inside the Blaze process, so it inherits Blaze's env (CONFIRMED: Program.cs). |
| Blaze mint endpoint | `POST http://<blaze>:<ApiServerPort>/<ApiServerIdentifier>/observers`, header `X-Observer-Key: <ObserverKey>`, body `{"player":"<gamertag>"}` |
| Mint answer | `200 {"name":"@Observer<k>","token":"<token>","relay":"<ip>:<port>"}`. 403 on a bad key, 404 when the player has no relay-hosted game, 409 when that game is not in its lobby (not INITIALIZING/PRE_GAME). |
| Token | `<gameId>:<expiryUnix>:<mac>:<name>`, where `mac` = the first 32 lowercase hex characters of HMAC-SHA256(key UTF-8, `"<gameId>:<expiryUnix>:<name>"` UTF-8). Expiry = mint time + 6 h. |
| Token test vector | key `test-key`, gameId 42, expiry 1900000000, name `@Observer1` → mac `cce8e2818def94c061161900bf40dd46`, token `42:1900000000:cce8e2818def94c061161900bf40dd46:@Observer1` |
| Relay observer port | TCP, the same number and bind address as the relay's UDP port |
| Game env (observer copy) | `NHL_OBSERVER=1`, `NHL_OBSERVER_TOKEN=<token>`, `NHL_OBSERVER_STREAM=<relay>`, `NHL_PROFILE_NAME=<name>` (the gamertag Blaze sees) |
| Match-wide env (every copy, test only) | `NHL_PROBE=1`, `NHL_DET_CAMGATE=1` |
| Rig | `scripts/e2e/otp_match.ps1 -Observer` (third copy, `127.0.0.4`, profile dir `out\online-local\p3`) |

## 3. Sequence (v1)

1. P1 creates a Team Play session and P2 joins it, as `otp_match.ps1` does today.
2. The rig mints an observer: `POST .../observers {"player":"Player1"}`. Blaze stores a pending ticket {name, token, gameId}.
3. The rig starts copy 3 with the game env above. Its host code opens TCP to `relay` and sends the hello (5.2). The relay answers `OK`, and from then on admits a DirtySDK connection from that peer IP as this observer.
4. Copy 3 signs in as `@Observer<k>`. Blaze accepts the name only for a pending, unused, unexpired ticket and marks the session as an observer.
5. Copy 3 walks Community > Lobby > Team Play Lobby and joins Player1, as P2 did. Blaze puts it in the game's observer collection and sends it its own NotifyGameSetup (4.2). Players hear nothing.
6. Copy 3's ConnApi connects to the relay. The relay replays every LobbyMessage forwarded so far, forwards later ones, and sends it the players' RosterUpdates and Readiness.
7. The players advance, set up and load. Copy 3 runs stock setup with the suppressions in 6.2 and reaches StartMatch with a facade and a QueueManager.
8. From StartMatch on, copy 3's feeder turns relay TICK frames into merged 0xFC records and pushes them into its OCUQ (r8). It sends nothing at any point.

## 4. Blaze side (`tools/blazeserver`)

### 4.1 State

- **New `Observers.cs`:** the ticket store (by name), `Mint(player)`, `Mac(...)` and `TryLogin(name)`. Tickets are single-use for login.
- **`ServerPlayer.Observer`:** the ticket, or null for a normal player.
- **`ServerGame.Observers`:** `ConcurrentDictionary<long, (ServerPlayer Player, ReplicatedGamePlayer Entry)>`.
  - It is never part of `ServerPlayers`, `ReplicatedGamePlayers`, `FirstFreeSlotId`, `HasSpaceForPlayer`, game-list head counts, `ServerManager.SetUserGame`, `TelemetryForwarder`, `ReportTrust`, `ResultForwarder`, `EashlStats`/`Clubs` or matchmaking.
  - Each of those reads only the player collections today, so keeping observers in their own collection excludes them (CONFIRMED by reading ServerGame.cs and GameManager.cs).

### 4.2 Join and setup

- **Join.** `JoinGameAsync` from an observer session ignores the request's target and joins the ticket's game. It skips `HasSpaceForPlayer` and `InformPlayerJoining`, so the relay reserves no slot.
  - It refuses a game with no `Instance` (peer-hosted).
  - It refuses a game whose players hold `mSlotId = capacity−1` (A2-12, out of v1).
  - It answers `JoinGameResponse{JOINED_GAME}`.
- **The observer's own entry.** Build it with `ToReplicatedGamePlayer(slot = capacity−1, ...)`, taking the address the same way `AddGameParticipant` does for the game's topology.
  - Set `mPlayerAttribs = {"_GI":"1"}`. That is side 0 (d1b C7: "1"→0), a valid local side (a1 finding 8). It is pinned: the observer cannot change it.
  - Capacity is the sum of `mSlotCapacities`.
  - HYPOTHESIS: the client accepts `mSlotId < capacity`. Slot id = capacity is the A2-12 alternative.
- **NotifyGameSetup to the observer only:**
  - `mGameData` = the game's `ReplicatedGameData`, unchanged (same object the players got).
  - `mGameRoster` = the players' entries ordered by `mSlotId` ascending, then the observer's entry.
  - `mGameSetupReason = JoinedReason()`.
  - HYPOTHESIS D3: the client keeps that order and it equals each player's list order. The game logs (6.4) check it.
- **Players are never told.** No NotifyPlayerJoining, NotifyPlayerRemoved, NotifyPlayerAttribChange, NotifyGamePlayerStateChange or NotifyPlayerJoinCompleted names an observer to a player.

### 4.3 Fan-out to observers

- Add `ServerGame.Watchers()` = `ServerPlayers.Values` plus the observers' `ServerPlayer`s. Use it at every site that tells members about the game or about a *player*:
  - ServerGame: NotifyPlayerJoining (:329), NotifyPlayerRemoved (:381, :463 GAME_DESTROYED), and the admin change near :441;
  - GameManager: NotifyGameSessionUpdated (:509, :685), NotifyGameStateChange (:537), NotifyPlayerAttribChange (:562), NotifyGamePlayerStateChange and NotifyPlayerJoinCompleted for player targets (:606, :614, :625), and NotifyGameSettingsChange (:707).
- Never use it for game chat (MessagingComponent :71).
- After the fan-out, observers' roster entries for players are updated exactly as the players' own copies are.

### 4.4 Fences (sender is an observer session)

| RPC | Behaviour |
|---|---|
| CreateGame, ResetDedicatedServer, StartMatchmaking | error `GAMEMANAGER_ERR_PERMISSION_DENIED` |
| AdvanceGameState, SetGameSettings, UpdateGameSession, FinalizeGameCreation | success, no effect, nobody notified |
| SetPlayerAttributes | applies to its own entry only; `_GI` stays `"1"`; NotifyPlayerAttribChange to the observer only |
| UpdateMeshConnection | only target = itself (or 123): CONNECTED sends NotifyGamePlayerStateChange(ACTIVE_CONNECTED) and NotifyPlayerJoinCompleted to the observer only; other targets ignored, DISCONNECTED never removes anyone |
| RemovePlayer | self only: removed from `Observers`, NotifyPlayerRemoved to itself only; any other target refused |
| GameReporting / GameReportingLegacy submit | the same answer a player gets, but nothing is stored, forwarded or counted |
| Messaging into the game | dropped |

When the Blaze connection closes, the observer is removed silently. A player name starting with '@' stays refused (existing).

### 4.5 Blaze check (runnable)

`tools/tests/test_observers.cs` + `tools/tests/test_observers.ps1`, following `test_gm_security`. It must cover:
- that a mismatched name or gameId is refused;
- that `Watchers()` includes observers while the player-only paths do not.

The token vector is checked by the relay check (5.4), and the roster order by `otp_match.ps1 -Observer` (a wrong order desyncs the observer's digests).

## 5. Relay side (`tools/zamboni/ZamboniDedicated`)

### 5.1 Observer objects

- **Class:** a new `Observer` class, never in `_players`.
- **Fields:** the TCP peer IP, the token's name, `ReliableConnection?` (null until the DirtySDK connection), `Ready`, and the writer queue.
- **Limit:** at most 4 observers per relay.

### 5.2 TCP stream (`ObserverStream.cs`, `ObserverToken.cs`)

- **Hello (client → relay):** one ASCII line, `RSOBS 1 <token>\n`, at most 512 bytes, within 5 s of connecting.
- **Check:** the relay checks `gameId` == its own, `expiry` > now and the MAC (constant-time compare). Its answer is `OK\n`, or `NO <bad-token|expired|wrong-game|full>\n` and close.
- **After `OK`:** the client sends nothing more; any byte from it closes the stream.
- **Frames (relay → client), little-endian:** `u32 len` (bytes after this field) | `u8 type` | body.
- **TICK frame (type 1):**
  - The relay sends one per CombinedInputs round, normal or catch-up, in send order, built from the same `inputs` dictionary the players' packets use.
  - Body: `u32 n` (relay tick, `_ticksRun`) | `u8 flags` (bit 0 = catch-up) | `u8 rosterVersion` | `u8 count` | `count ×` { `u8 slot` (relay slot = Blaze `mSlotId`) | `u8 kind` (1 Empty, 2 Guaranteed, 3 Supersedable, 4 Disconnected) | `u16 len` | `len` payload bytes }.
  - Entries cover every connected player (sender included, unlike CombinedInputs), in ascending slot.
  - Rounds the relay skips (4+ empty ticks) send no frame.
- **TICK test vector:** n = 7, no catch-up, rv = 2, slot 0 kind 2 payload `AA BB`, slot 1 Empty →
  `12 00 00 00 01 07 00 00 00 00 02 02 00 02 02 00 AA BB 01 01 00 00`.
- **Replay:** the relay keeps every TICK frame from the match's first round and sends them all on `OK`, then live frames. A ponytail ceiling: about 6 KB/s for 2 players, all in memory. Add a cap when matches run longer than one hour.
- **Writer:** one writer thread per observer, fed by a queue; the tick thread only enqueues (plan 6.1). A write error or more than 30 s of queue drops the observer.
- **End:** EOF on the TCP stream means the relay stopped or dropped the observer.

### 5.3 The observer's DirtySDK connection (Dedicated.cs)

- **Admission.** A ConnectionRequest whose source IP exactly equals an `OK`'d observer's TCP peer IP becomes that observer's connection. Observers are checked before `_joiningPlayers`: loopback addresses all share one join key (`JoinKey`), so a player reservation could otherwise capture the observer. Requests that arrive before the hello are ignored, as for unknown players today, and DirtySDK retries.
- **Sent to the observer:**
  - ConnectionAccept;
  - then every LobbyMessage forwarded so far (a new `_lobbyLog`, as forwarded after the grouper), then each new one from any sender;
  - the current RosterUpdate, then every later one (the players' mask and version, never the observer's own bit);
  - Readiness(true) once both the match has started and the observer has sent Ready;
  - keepalives, sync pings and retransmits as for players.
- **Received from the observer:** acks, resend requests and sync are processed. Readiness sets `Ready`. LobbyMessage and PlayerInput are dropped and counted (`observer sent N messages` in the log). Disconnect removes it.
- **Kept out of:**
  - `AllPlayersReady`, the roster mask, CombinedInputs, catch-up, `_consecutiveEmptyTicks`;
  - SyncVote, CheckLaggingPlayers, the stall kick, `Kick`, `PlayerLeavingAction`, PlayStarted and telemetry kicks;
  - the stop-when-empty rule and the `_maxClients == 2` head-to-head rule.
- **Its own timeout:** an observer silent for 30 s is dropped quietly (log line only).
- **Tick log:** `{"k":"observer","ev":"join|leave","name":...}`.

### 5.4 Relay check (runnable)

`tools/tests/test_observer_relay.cs` + `.ps1`. It covers:
- the token and TICK vectors;
- a loopback run with two ZamboniSynth clients plus one observer. Pass when:
  - the observer gets TICK frames whose entries equal the tick log's;
  - the players' RosterUpdate mask has 2 bits;
  - the players' CombinedInputs hold one entry each;
  - the observer never delays the start;
  - killing the observer changes nothing for the players.

## 6. Game side (behind `NHL_OBSERVER=1`)

### 6.1 Files

- `src/online/observer.h`: `bool nhl::observer::On()`, and the feeder entry points used by the hooks.
- `src/online/observer.cpp`: the role hooks (6.2).
- `src/online/observer_feed.cpp`: the TCP client and the feeder (6.3).
- An edit to `src/online/sync_vote.cpp` (the one existing hook on sub_831417E0), plus the CMake source list.
- **One guest function takes one hook** (CONFIRMED: probe.h). None of the targets below is hooked in `src/` today, except sub_831417E0.
- Hook pattern: `REX_EXTERN(__imp__sub_X)` and `extern "C" REX_FUNC(sub_X)`, calling through when not an observer.

### 6.2 Role hooks (observer only; addresses from a1 and r8)

| Hook | Address | Action |
|---|---|---|
| Local index | sub_83214580 | Call the original. If gd+0xA4 is still 0 (self not found), write N+1, where N is the count of the last '@'-filtered list sub_83147D98 returned (hook it to record its output count). Abort the observer (log, call through from then on) if N = 12. gd = *(*0x83BFE99C + 0x20). |
| ConnectionWaiter | sub_83148028 | return 1 (a1 finding 6) |
| 'osdk' enqueue | sub_83142DB0 | drop every message |
| ParallelSync post | sub_8320FA60 | return |
| TurnChooser done | sub_8320FD20 | return |
| GameInterface interceptor | sub_832120B0 | return (keep the receiver sub_832122C8) |
| CreatedPlayer build | sub_83216E30 | return |
| Input driver | sub_8313A930 | return (no build, send, direct push or checker) |
| Checker comparison | sub_831417E0 | return, inside sync_vote.cpp's existing override |
| Own-flag gate | sub_83217878 (after) | write 0 to *0x83D18BEC + 0x1C4 + 8 × byte[0x83D18BF1] |
| Local side | sub_83216400 (after) | facade = *0x83C175CC; setup = facade+0x24; write setup+0x48 = 0 (the side of the pinned `_GI` "1") |
| Multi comm receive | sub_83210B60 | post nothing, from comm creation on. The observer gets no CombinedInputs, so the ring stays empty (a1 finding 24); without this hook, kind-5 polls would queue type-6 drops of every player before StartMatch (r8 finding 2). |
| 'osdk' receive and pump | sub_8320F290, sub_831423A0 (after) | Hold a message while router+0x4C ≤ 0 or its handler slot router+0x18+4×type is null, and queue every later message behind it. After each pump, deliver held messages in order while deliverable (a1 finding 7). |
| Magnum state 5 | sub_8320F790 (after), sub_83148310, type-9 delivery | Hold type 9 until sub_8320F790 has run, then zero both MagnumManager blobs (keep its pointer writes). sub_83148310 uses GameTeam[side of the sender slot]+0x9668 (a1 finding 8). Log on every copy whether state 5 ran. |
| Setup timeouts | sub_832169B8, sub_8320FAD0, sub_8320FBB8, sub_8320FDE8 | Refresh their start fields to "now" before calling, until 180 s after comm creation. Then stop refreshing, so the stock timeout fails setup (state 9) and the observer leaves by the stock path. |
| Presentation latch | sub_8331EBF8, sub_8331E750 (after) | S = 0x83C1D220: set S+0x24 bit 0x01000000, so the observer is never later than the players into SYNCHING (f5 finding 6; a1 finding 18) |
| StartMatch prep | sub_8313E798 (before) | reset the feeder |
| Merge | sub_8313EA38 | replace with the feeder's push (6.3) |
| Front end | none in v1 | The pinned `_GI` should stop the C5 self-kick (d1b C5: the kick needs a local user with no group). If the log shows `OSDK_OTP_RDY_KICK` or a Blaze RemovePlayer from the observer, find the native call under Apt `_LeaveSession` and return from it on the observer (HYPOTHESIS; d1b line 61 names the Apt branch). |

Camera (a8):
- The test sets `NHL_DET_CAMGATE=1` on every copy, so the cut-in gate no longer depends on any copy's camera choice.
- The observer logs its +0x1BC (vfn 0x1E8) once per match, and warns when CAMGATE is off and the id is 5 or 0xB.
- pad[9] reaches the sim verbatim through the feeder.

### 6.3 Feeder (observer_feed.cpp; follows r8 "Decode and merge" and finding 15)

- **Stream thread.** It connects to `NHL_OBSERVER_STREAM` at startup, from local address `NHL_ONLINE_IP` when set, and sends the hello. It retries every 2 s until `OK`, and logs `NO` reasons. It appends parsed TICK frames to a mutex-protected deque. It never touches guest memory.
- **State.** All of it is reset at StartMatch prep:
  - 12 previous-state records (guest buffers the feeder owns, zeroed);
  - per-slot saved wire bytes, and a per-slot "has delivered non-Empty" flag;
  - a per-slot FIFO of decoded records;
  - the set of present slots;
  - the relay-slot → game-index map, read from the multi comm's ConnApi-to-game-index table that sub_83213C88 built (HYPOTHESIS: relay slot = ConnApi index, d1b C11).
- **Per TICK frame, in order from the first frame ever received.** For each present slot s (mapped to game index g):
  - **kind 2 or 3 with len > 0:** save the bytes, mark s as delivered, then decode with sub_831454F8 and unpack with sub_83145230 against g's previous-state record, and queue the result.
  - **Empty, or kind 2/3 with len 0:** if s has delivered, queue the saved bytes again (decoded the same way); otherwise queue nothing.
  - **Drop.** s is missing from a frame after it appeared, or has kind 4. That frame gives s one zeroed contribution with byte3 = 2 and +0xA = 1<<g, and s leaves the present set (r8 finding 15). Untested in v1.
- **Gate.** v1 applies the gate per slot. That is exactly what each player's copy does in a 2-player match, where the stock gate covers the one other relay index. With 3 or more players the stock gate is global and may treat early entries differently (r8 finding 2; HYPOTHESIS, r8 open question 1).
- **Merge.** While every present slot has a queued head: copy the first slot's record as the base, fold the later slots in slot order with sub_831456F0, and set byte3 = 2. Then push through OCUQ vfn 0x14 (sub_8313DA90) and pop the heads. If the push returns 0, keep the heads and retry on the next merge call. With one present slot, push its record verbatim (r8 finding 6).
- **Never** use sub_8313A500 or sub_8313B1C8 (phantom valid entry, r8 finding 8).
- **Catch-up frames** are fed like any other frame.
- **Self-check:** at every 0x80 record, compare the observer's own sync record with the players' records carried in their Guaranteed inputs (d1b; the sub_8320EDB0 hook in desync_trace.cpp). Log `[observer] sync mismatch idx=…` and keep running.

### 6.4 Logging (every copy with NHL_PROBE=1, and the observer)

- **Roster.** Log the ConnApi-to-game-index table after sub_83213C88, and the PlayerSetup ids by index after sub_83216400, to check D3.
- **SITCOM.** Log transitions (the setter sub_8330C890: old state, new state, probe stream index), to show a missed or early barrier exit.
- **Feeder (observer).** Log each record's index, its slot mask and its tick n every 300 records, plus the stream lag (frames queued).

### 6.5 Game-side implementation notes (exp/observer-game)

Where the code differs from 6.1-6.4, and why. CONFIRMED = read in generated/default.

- **gd** is `*0x83BFE99C`, not `*(*0x83BFE99C + 0x20)`: sub_83214580 loads it and reads +0xA4 straight away (CONFIRMED).
- **Local side.** The setup object is r3 of sub_83216400; sub_83213168 stores the local 'O'/side/'P' at that object's +0x44/+0x48/+0x4C (CONFIRMED). The hook writes r3+0x48 = 0 after every sub_83216400, also when the list was already built (early return).
- **N** is the count at out+0x14 that the last sub_83147D98 call wrote (CONFIRMED: it appends to out+8 and sub_83214580 reads the count at that offset).
- **Setup timeouts.** sub_8320FAD0 stores its own start at entry and blocks inside, so a refresh before the call does nothing. Instead, within the window: sub_8320FAD0 is called again when it returns 2 (timed out); sub_8320FBB8's 2 becomes 0 (it has already reset its start); sub_8320FDE8's 1 (more than 10 s) becomes 0; sub_832169B8 gets setup+0xB0 = the guest clock (sub_82E54D08 vfn 4) while the inner state is 0. The window starts at the first sub_83214580 call that finds gd+0xA4 = 0 (setup state 0, where the comm is created).
- **Magnum.** The sender's side comes from the PlayerSetup (+0x54) of its game index, recorded through sub_83213168 while sub_83216400 runs (non-guest setups in list order). HYPOTHESIS: sub_83148310's r5 is that game index. Type 9 is held only while the state-5 gate ((gd+4)+0x34 == 1, sub_832129A0) is set and sub_8320F790 has not run, so modes without state 5 never hold it.
- **Merge order.** The merge takes the QueueManager's own slots (QM+0x4C[i] != -1 for i < QM+0x44) in game-index order, as the stock merge does. A dropped slot leaves the merge when the stock drop handler marks QM+0x4C[g] = -1, also as stock. The relay slot only picks the per-slot queue, through the ConnApi table at comm+0xC60 (12 x {u32 game index, u8 active}, logged after sub_83213C88).
- **Comm receive.** Muted without a drain call: the observer gets no CombinedInputs, so the ring stays empty (a1 finding 24).
- **Self-check (6.3): implemented.** Traced in generated/default: sub_8320ECA0 appends up to 6 raw 12-byte records after the input and sets byte1 |= 0x80; on receipt sub_832107D8 reads them from decoded+d[0] to the decoder's return value (sub_8313E540 passes it as r6). The feeder reads them per relay slot before the unpack; this copy's own records come from sub_8320EDB0 (a one-line call in desync_trace.cpp's hook). Matched by game time, each (slot, time) once; a difference logs `[observer] sync mismatch idx=<game time>` and play goes on.

- **Camera log** sits in src/sim_camera_gate.cpp's existing vfn 0x1E8 hook (sub_83462FE0, one hook per function), once per StartMatch.
- **Stream.** The thread starts at process start (5 s delay for logging), retries every 2 s until OK, and does not reconnect after EOF, since a reconnect replays the match from its start.
- **Rig (section 7)** is not in this branch: it needs the Blaze and relay sides. tools/tests/test_observer_feed.cpp checks the frame parser (the 5.2 vector) and the per-slot rules.

### 6.6 Phase 6 game side (exp/observer-game, after v1)

Nothing here has run. HYPOTHESIS items are listed in the branch report.
- **Menu walk (C4), `observer_walk.cpp`.** Uses the scripted pad (NHL_DEV_PAD, a temp file when unset; NHL_DEV_PAD_REAL defaults to 1) and screen anchors from the loose-tree asset-open hook (one line in src/loose_tree_device.cpp). Path as `otp_match.ps1` P2, per NHL_OBSERVER_MODE (teamplay: Team Play Lobby; versus and hut: Versus Lobby). Every anchor wait times out and the walk goes on blind. A rig must not also walk the observer.
- **Catch-up (C3 LIVE), `observer_feed.cpp`.** Frames are decoded only while a slot has fewer than 32 records ready. The sim's tick = the last pushed record's tick less the OCUQ's queued records (+0x10 / 2). Guest clock x8 from more than 60 ticks behind LIVE until within 30; PlaybackUpdate (sub_83367988) sleeps 50 ms per render frame meanwhile. At most 600 records sit in the OCUQ.
- **Mid-match join (A3).** No extra game-side load path: the copy runs stock setup on Blaze's replayed notifications and the relay's replayed lobby log, then starts at the latest faceoff from a players' checkpoint (SNAP frame, type 4: the checkpoint bytes; `documentation/online/spectating-live-join.md`) and plays the TICK history from there fast. Lobby messages forwarded after the first TICK round come in the stream as C3b LOBBY frames (type 3: `u32 n | u8 senderSlot | u16 len | payload`), so they no longer reach a late joiner during setup. The feeder keeps them in stream order and hands each to the held-message queue (the `sub_831423A0` pump hook delivers it through `sub_8320F290`) once the sim's tick (last pushed record's tick less the OCUQ backlog) reaches n. It does not wait only for the record to be pushed, because the OCUQ can hold hundreds of records. After the end-of-match switch the rest go at once. `sub_8320F290` reads only r6/r7 and posts with slot 0, so the sender slot is only logged. HYPOTHESIS: the payload equals that r6/r7 buffer.
- **Match end (r8 open question 9).** When facade+0xCC == 9 or QM+0x40 is set after a StartMatch, the observer sets QM+0x40 like the players' sub_83142DF0 and pushes empty records (byte0 0xFC, byte3 2) from the input-driver hook whenever the OCUQ holds fewer than 4 frames. The walk presses A on `onlinepostgame.big`.
- **Pause.** The observer cannot request one: its flags never reach a record. A player's pause reaches it in the records, and its pause FE's routed writes are muted by the sub_832120B0 hook.
- **Versus link-down.** sub_83210FB8 is skipped on the observer: its own relay link dying must not post drops for slots 0 and 1.
- **Camera, `observer_camera.cpp`.** After sub_834665C0: broadcast = +0x1BC 2 plus state+0x430 = 1; follow puck = +0x1BC 1; follow player = +0x1BC 6 with state+0x490 = the player (0-39). A change writes +0x1BC and +0x1FD (vfn 0x28 then calls sub_834674D8). The front end drives it through C9; LB/RB or Q/E and Y or Tab are fallbacks. The vfn 0x1E8 hook also returns 2 for 5/0xB on the observer.
- **In-game spectating (C8), `observer_session.cpp`.** On() is a runtime flag. The network pump hook (src/chat_hooks.cpp → src/online/match_rules.cpp, which now reads attribute values up to 256 characters) passes the current Blaze game and its attributes every pump. The first pump that shows RSOBS on a new game turns the role on and starts the stream from RSOBS/RSREL, with no walk. When that game is gone or replaced, the role turns off: the stream closes (socket closed, generation bumped), the clock goes back to x1, role state resets (`ResetRole`; G2's alias state belongs there too), the camera's saved profile id is restored, and the feeder resets at the next StartMatch. A game that was left never restarts the role (`SpectateSession`, tested). With NHL_OBSERVER=1 the role is on from start-up and takes the first game joined. HYPOTHESIS: the game reaches the SDK registry in the pump that handles NotifyGameSetup, before setup state 0 (sub_83214580).
- **Leaving (C9 `RequestLeave`).** Back and Start are not bound. In the match, the feeder pushes one record that drops every QueueManager slot, so the stock drop handler (sub_83146CE8 → sub_831423E0) finds no humans, stops the merge and shuts the comm; FeedIdle then runs the sim on to the stock end. Before the match, the setup window closes, so the stock timeouts fail setup (state 9). HYPOTHESIS: both stock flows take the copy out of the Blaze game and back to the menus. The native under Apt `_LeaveSession` would be the direct path, but its address was not found statically.
- **C9 API** (observer.h): `Active`, `CatchingUp`, `SecondsBehindLive` (LIVE minus the sim's tick, at 30 ticks per second), `DelaySeconds` (RSDLY; -1 on the launcher path), `RequestLeave`, `CameraPreset`/`SetCameraPreset`/`NextFollowPlayer`, `WatchersOnThisGame` (RSWCH, on every copy), `LiveGamesHint` (nullptr), `RequestSpectate`, `RemoteSpectatePending`. Fallback camera keys: Q/E or LB/RB for presets, Tab or Y for the next player.
- **Website Watch (`RequestSpectate`).** It injects an accepted Xbox invite (src/online/online.cpp `AcceptGameInvite`) whose XSESSION_INFO XNKID holds the game id big-endian in both halves, then broadcasts XN_LIVE_INVITE_ACCEPTED. The game's own invite flow then sends the JoinGame on its own thread. The server finds the game by id directly, or through FindByXnetSession. It returns Busy while a game is in the registry (lobby or match), in an offline match, or while another request is pending. It returns NotOnline when online is off or the Blaze pump has not run for 5 s. HYPOTHESIS: the invite flow names the game by the XNKID's first or second 4 bytes read big-endian, and it accepts an XNKID without the online-peer bit and an empty XNADDR.
- **Live games in lists.** No client-side filter was found statically. s2-a3 finding 27 says a lobby room's game list shows games in any state (server side, GameManager.cs Matches), and the FE has an in-progress icon (`external/ion_online/artassets/gamesroomcarouselicons/gamesroom_inprogress.big`). So the list's content is decided by the server. Whether the room UI lets a user pick an in-progress entry is unverified.

### 6.7 Versus/HUT and full lobbies (exp/observer-versus)

Two items of section 9, done. Nothing here has run.
- **Versus/HUT, `observer_versus.cpp`.** Modes other than the team modes 3/5/7/8/9/10 (the test sub_8313D450 makes) run on the 2-player comm, which keeps no ConnApi table and posts nothing for Empty. The feeder then takes `PairRules` (observer_modes.h, tested by tools/tests/test_observer_pair.cpp): relay slots map to game index by rank, Empty waits, and with `NHL_VERSUS_REPEAT=1` (the observer's must equal the players') Empty repeats the last input once both slots have sent one. The 2-player receive sub_83210EE8 is muted. The game's own OSDK mode decides; the named mode (`NHL_OBSERVER_MODE`, or RSMODE on a C8 join) is only checked against it. HYPOTHESIS: relay slot rank = game index (D3).
- **Full lobbies (A2-12), `observer_alias.cpp`.** With 12 players the local-index preset writes 12 (player 12's) instead of aborting, and aborts only above 12. While aliased, the type-2 receiver, CreatedPlayer apply and the drop handler run with gd+0xA4 = 13, and 29 own-flag tests on the local slot answer 0, so player 12 stays remote on this copy. Blaze gives such an observer mSlotId 12 (C7 `ObserverAliasSlot`).
- **Per game.** `ResetRole()` clears the alias and the pair rules, so a runtime spectate join starts clean; `ResetFeed()` clears the pair rules at StartMatch.
## 7. Rig and test

- **Script changes.**
  - `online_test.ps1 -ObserverKey <k>` writes `ObserverKey` into the yml and sets `NHL_DEDICATED_OBSERVER_KEY` for the Blaze process.
  - `online_local.ps1 -Name <gamertag>` overrides `NHL_PROFILE_NAME` when used with `-Only`.
  - `otp_match.ps1 -Observer`:
    - generates a random key;
    - after P2's join (shot `p_06_sides`), mints the observer and starts copy 3 with the game env plus the `-Env` switches;
    - walks copy 3 like P2: title, Community > Lobby > Team Play Lobby, join, then A at Set Ready, Advance and Position Lock, with no LEFT/RIGHT and no in-play pads;
    - copies `p3_*` logs and digests;
    - takes a default `-Budget` of 660 s and the 11-min game-run lock.
  - First run: check `shots\p3_05_room` for where the observer's room list puts Player1. Blaze joins the ticket's game whichever player is picked.
- **`tools/analysis/digest_compare.py`:** also report rows after kickoff present in only one file (its known bug), with a count.
- **Runs** (each holds `D:\rinkside-wt\game-run.lock`, after `D:\rinkside-wt\perf\results\p1\result.md` exists):
  - base: `otp_match.ps1 -Out <r>\base -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"`;
  - observer: `otp_match.ps1 -Out <r>\obs -Observer -Env "NHL_PROBE=1,NHL_DET_CAMGATE=1"`.
  - Then `digest_compare.py` on p1/p2, p1/p3 and p2/p3, with p1/p2's kickoff passed as `--kickoff` to the p3 pairs.
- **Pass (all must hold):**
  1. p3 equals p1 and p2 on every common row from kickoff to the end.
  2. Rows only p1/p2 have lie after p3's last row (it lags at stop), and number at most 300.
  3. p1 equals p2 from kickoff in both runs (as E2).
  4. Players' timing in obs is within these limits of base:
     - median "A ms" and "frames/pass" (probe roll lines) within ±10%;
     - relay catch-up ticks equal;
     - starved ticks per slot within ±20%;
     - "Play started (N ms after the games loaded)" within ±5 s.
  5. The relay log shows the observer was in no CombinedInputs, roster mask or vote. Blaze sent no notification naming `@Observer*` to a player.
- **Players' digests across runs** cannot be bit-equal: scripted pads are wall-timed, so inputs land on different ticks. "Match the 2-copy run" is therefore read as items 3 and 4. A third rendering copy also loads the CPU and GPU, which item 4 may show. If it does, repeat base with a third idle copy at the title screen before calling it a netcode effect.

## 8. Risks (highest first)

1. **Presentation timing.** If the latch is not enough, the observer reaches SYNCHING after the players' exit record X and waits forever. If it exits on a stale GOOF_OFF tail, it leaves early (f5 finding 6). The SITCOM log shows either. The fix is the plan's forced SITCOM at X (f5 finding 8), which needs X from the referee and so is out of v1.
2. **Roster order and slot map (D3, d1b C11).** A wrong order or map diverges at the first input after kickoff. The 6.4 logs show which.
3. **Gate.** With 3 or more players the per-slot gate can differ from the stock global gate. The 2-player test cannot show this; A1 with 4 copies can.
4. **Self-kick or setup failure on the observer.** Possible causes: C5, the 2-minute facade timer (a1 open question 8), state-9 paths not covered here, and slot id capacity−1 rejected. The observer then drops out of the match. The players are unaffected by design, which item 5 of the pass checks.
5. **Lobby ordering against ticks.** Pause-menu writes ride the lobby stream (UDP) while ticks ride TCP. With no pause in the test this does not apply, but it must be ordered before pauses are allowed (r8 open question 6).
6. **Setup state 5 (Magnum)** is gated on an unknown mode (a1 finding 8). The log shows whether it ran.
7. **Room list.** In Community > Lobby, players see `@Observer<k>` as a room member. The game itself never names it, but the rig must mint after P2 joins, or P2's blind walk may pick the observer.

## 9. Left for later

- **Headless referee** (plan 2.7): a non-FE join (Blaze places it without the lobby walk), a null GPU and audio, and the period-end callback sub_8330D1E0.
- **Mid-match join (A3, F5):** decode bases or forwarded merged records, plus the forced faceoff join. The relay's full replay already covers late connects before the first faceoff.
- **Spectator camera (S3):** hook sub_834665C0 for a broadcast look while keeping +0x1BC out of {5, 0xB}.
- **Versus/HUT observers:** done in 6.7.
- **Full lobbies (A2-12):** done in 6.7.
- **Online pause menu, match end** (r8 open question 9), and **drops** beyond the v1 rule.
- **Production:** spectator relay fan-out, a spectator delay (since dropped: delay is 0, see section 12), the observer cap, hiding '@' members from room lists, a replay-log cap, the spectator NAT case (observer and player behind one IP), and security fix 11.

## 10. Assumptions

- OTP's capacity is at least 3, so slot capacity−1 is free in a 2-player lobby. It is unverified for the rig's "Create Session" defaults.
- Team Play setup's 'osdk' messages reach the observer through the relay's forwarding alone. The Apt lobby's MSG_ADVANCE also arrives this way or through Blaze's NotifyGameStateChange (HYPOTHESIS).
- Players do not send inputs before every copy's StartMatch. The relay starts the match only when all players are Ready, so the observer's feeder may start from the first TICK frame.
- The relay index equals the Blaze `mSlotId` (CONFIRMED in GameServerCommunicator.cs:93). The ConnApi index equals the relay index on the observer as on players (HYPOTHESIS).

## 11. Server-side implementation choices (branch exp/observer-server)

The Blaze and relay sides follow sections 4 and 5. Where those sections were silent or loose, the implementation made these choices:

- **Relay, admission order.** When the observer's game connects, it gets ConnectionAccept, then the current RosterUpdate. The lobby replay waits for the game's first lobby message (its first ParallelSync post, which the observer lets out for this alone; the relay still drops it). Sent at connect, the replay was lost: the game opens its lobby streams in setup, seconds later (run 3.3-midmatch-i: 124 fragments sent, none received). Section 5.3 lists the lobby first.
- **Relay, observer addresses.** Once an address has carried an observer's DirtySDK connection, the relay never makes a player from it. A second endpoint on a live observer's address is ignored. This guards the shared loopback join key. The cost is the NAT case (an observer and a player behind one IP), which is already listed for later in section 9.
- **Relay, standalone mode.** A standalone relay (tests, ZamboniSynth) admits anyone as a player. On such a relay, a connection request from the observer's address that arrives *before* the hello becomes a player. Under Blaze (not standalone) it is ignored, as section 5.3 says.
- **Relay, token check order.** The MAC is checked first, so a forged token always reads `bad-token`. Then `wrong-game`, then `expired`.
- **Relay, silence.** The 30 s silence drop starts only once the observer's game has connected. Before that, its stream may sit idle while the copy walks the lobby screens.
- **Relay, at stop.** Queued frames get up to 1 s to drain before every stream closes.
- **Relay, tick log.** It also writes `{"k":"observer","ev":"connect","name":...}` when the observer's DirtySDK connection is admitted. A `leave` line carries `why`.
- **Blaze, sign-in.** An observer name with a valid ticket skips `RequireVerifiedPlayers`. It is refused if its account id equals a signed-in player's, because `AddServerPlayer` would otherwise drop that player's session.
- **Blaze, mint endpoint.** The endpoint exists only with `ObserverKey` set, so it answers 404 when observers are off. A body without `player` gets 400.
- **Blaze, join errors.** Ticket game gone: `GAMEMANAGER_ERR_INVALID_GAME_ID`. No relay (peer-hosted): `GAMEMANAGER_ERR_PERMISSION_DENIED`. A player in slot capacity−1: `GAMEMANAGER_ERR_GAME_FULL`.
- **Blaze, attributes.** An observer's SetPlayerAttributes replaces its attributes as a player's would, with `_GI` forced back to `"1"`.
- **Blaze, mesh reports.** Only CONNECTED about itself (or 123) has an effect. ESTABLISHING_CONNECTION is ignored.
- **Blaze, removal.** NotifyGameRemoved also goes to observers (Watchers), with the GAME_DESTROYED removals.
- **Blaze, messaging.** An observer's messages go to nobody but itself (its echo), whatever their target: room chat, users, playgroups or its game.

Gaps from v1, closed in the production pass (11.1): a later player taking the observer's slot (C7), and a pending name signed in by someone else (the hello address check).

### 11.1 Production pass (branch exp/observer-server, after the custom-spectating merge)

- **Mid-match join, Blaze.** Each game logs what its members heard after setup: state changes, and players joining and leaving. The change that leaves the lobby also records the roster at that moment.
  - An observer joining after that gets NotifyGameSetup with the game data and the roster as they were when the match began.
  - Once its own CONNECTED completes its join, it gets every logged event since, in order: NotifyGameStateChange, NotifyPlayerRemoved for a player who left, and NotifyPlayerJoining plus NotifyPlayerJoinCompleted for one who joined.
  - This is the sequence a copy there from the start saw, so the roster lines up with the relay's TICK replay from round 1.
  - HYPOTHESIS: its game then walks setup and loads as the players' did, and handles the replayed removals as theirs did (including the join/complete pair standing in for a later joiner's connect).
- **Mid-match join, relay.** No change: the stream replays every frame from the match's first round, and Readiness goes to an observer's game once the match started and it is Ready.
- **Delay: none** (contract change, the user's call: as close to live as possible). Every TICK, LIVE and LOBBY frame goes to the observers as soon as it is built (the fan-out wakes once per tick). The 5 s / 30 s rule is gone, ranked and club games included, and there is no knob for it.
- **Relay end.** When the relay stops, queued frames get up to 2 s to go out, then the streams close.
- **LIVE** goes out about once a second, also during a joiner's catch-up and first of all right after OK, so the joiner knows how far it must fast-forward. It only ever goes at a frame boundary.
- **Fan-out (performance pass; the host has 2 cores).**
  - The tick thread writes each frame once, into a shared log of pooled 64 KB blocks: no allocation, no lock (except once per new block) and no I/O. It wakes one fan-out thread at most once per tick (`Kick`, at the end of `Dedicated.Tick`).
  - That one thread serves every observer of the relay. It holds a byte cursor per observer and sends everything new in one non-blocking gather send straight from the blocks, at most 256 KB per observer per turn so a joiner's catch-up cannot starve the others. A full socket (256 KB send buffer) just waits for the next wake.
  - Observers have no queues of their own. One that stays behind is dropped: 30 s once it has caught up, or 5 min for its first catch-up.
  - With no observers the thread sleeps until one comes; otherwise it wakes once per tick with new data, and once a second.
- **Replay log.** The log stays in memory up to 32 MB. Older whole blocks are then written to a temporary spill file (one 64 KB positional write each, deleted on close) by the fan-out thread, and a late joiner's catch-up reads them back on that thread. If the spill file fails, the log stays in memory.
- **Shared IP.** Loopback is unchanged: the exact address decides, and an address that carried an observer never becomes a player. On any other address, a pending player reservation takes the next new endpoint before a pending observer. HYPOTHESIS: a player's game connects within seconds of its reservation, while an observer's walks its menus first. The ConnectionRequest carries nothing that tells the two apart.
- **Pending-name gap.** The relay reports each good hello (game id, name, address): in-process through `ObserverStream.Hello`, from a managed relay as stdout `{"ev":"observer_hello","name","ip"}`, and over the node link as a `{"t":"observer_hello","uuid","name","ip"}` frame. Blaze takes an '@' sign-in only from an address that said that name's hello. Loopback addresses count as one machine. It waits up to 10 s for the hello.
- **Security fix 11.**
  - Feeds are authenticated by ticket. The plan's server-side delay is dropped: the delay is 0, by the user's decision.
  - Rate limits: 20 hellos per address per minute, and an observer's game sending more than 300 packets in one second is dropped.
  - Feeds carry no addresses: an observer's roster entries have none.
  - Observers are hidden from players' room lists, room counts, the room host, presence and the website's room snapshot.
- **Modes.** Any game on a dedicated game server (Team Play, EASHL, and Versus and HUT with `VersusOnGameServer`) takes observers. A relayed (H2HRelay) game does not: that relay only forwards packets. Its mint answers 404.
- **Blaze costs.**
  - Observer sessions are found by connection id in O(1) (`Observers.Sessions`), and a game's pending tickets are its own small set (`ServerGame.PendingObservers`).
  - C2b reads only the relay games in play (`Observers.InPlay`).
  - Expired tickets are swept at most once a minute.
  - The per-game event log restarts when the match begins and holds at most 256 events.
  - RSWCH goes out at most once a second per game.
  - Sign-in waits on the hello itself rather than polling.
- **Lists.** An observer's game lists (criteria and room lists) hold only its ticket's game, in any state. Its room member lists show only that game's players.

- **Lobby fan-out.** The tick thread only appends pre-match lobby messages to the stream (`PreMatchLobby`). The fan-out thread sends them over each observer's game's DirtySDK connection, from the first, once that connection is admitted (after ConnectionAccept and the roster). Every use of an observer's connection, on either thread, holds `lock (observer)`. The fan-out never holds the stream lock while taking it.

Gaps left:
- **Node path.** The C# side is done: `--game-id`, `observer_hello`, and C11 revoke. The node side (exp/spectate-node) is merged on integrate/spectating. With remote ZProtocol providers (no node link), '@' sign-ins are always refused (fail closed), and a revoke reaches no relay.

## 12. Spectating contract

Four agents built against this in parallel. Changes are recorded here.

- **C1. Mint.** `POST /<ApiServerIdentifier>/observers`, header `X-Observer-Key`, body `{"player":"<gamertag>"}`.
  - Success: 200 `{"name","token","relay","gameId","mode":"teamplay|versus|hut","delay":<s>}`.
  - Allowed while the game is INITIALIZING, PRE_GAME or IN_GAME; mid-match join is in scope.
  - Errors:
    - 404: the player has no relay-hosted game.
    - 409: the game has ended.
    - 403: the game refuses spectators (private or invite-only).
    - 429: the per-game cap (zamboni config `MaxObserversPerGame`, default 50).
  - delay is 0 for every game (changed: it was 30 s for ranked and club games and 5 s otherwise).
  - Clarifications (server):
    - A bad key also answers 403, as in v1, and a body without `player` answers 400.
    - "Private or invite-only" means the game is open to none of browsing, matchmaking or joining by player (HYPOTHESIS).
    - A full lobby whose last slot a player holds also answers 403 without `ObserverAliasSlot`.
    - mode comes from OSDK_gameMode: 1 is versus, 6 is hut, anything else is teamplay.
- **C2. Watchers.** `GET /<ApiServerIdentifier>/observers` with the same header returns `{"<gameId>": ["@Observer1", ...]}` for games with at least one admitted observer.
- **C3. Relay stream.** As in 5.2, plus:
  - Frame type 2 LIVE, sent once a second. Body: `u32 n`, the newest relay tick the stream may send.
  - No delay (changed): the relay sends every frame to observers as soon as it is built.
- **C3b. In-match lobby messages.**
  - Lobby messages forwarded before the match's first TICK round are replayed over the observer's DirtySDK connection once its game sends its first lobby message (see "Relay, admission order"), then forwarded as they come.
  - Lobby messages forwarded after the first TICK round never go to observers over DirtySDK, neither in the admission replay nor live. Each goes into the TCP stream as frame type 3 LOBBY.
  - LOBBY frames travel in send order with the TICK frames, after the TICK frame of the round in which they were forwarded. Like TICKs, they are sent at once and included in the from-the-start replay.
  - LOBBY body: `u32 n` (the relay tick `_ticksRun` when forwarded) | `u8 senderSlot` (relay slot = Blaze `mSlotId`) | `u16 len` | the LobbyMessage payload exactly as forwarded to players.
  - Vector: n = 7, sender 1, payload `AA BB` → `0A 00 00 00 03 07 00 00 00 01 02 00 AA BB`.
  - **Payload (amended):** exactly the buffer the game's 'osdk' receive sub_8320F290 takes: "gamedata", the router type at byte 8, then the body.
    - The relay strips the NetGameLink stream fragment header: every byte before "gamedata" in a message's first fragment, and as many bytes from each later fragment of that message.
    - A message ends with a fragment shorter than `NHL_DEDICATED_LOBBY_GROUP`. When that is unset, every fragment is a whole message.
    - HYPOTHESIS: the header is 12 bytes (stream ident 'osdk', kind, size), and later fragments carry one as long. The fragment layout is unproven (D3).
    - A fragment with no open message and no "gamedata" goes out unchanged.
- **C4. Game env for an observer copy.**
  - `NHL_OBSERVER=1`, `NHL_OBSERVER_TOKEN`, `NHL_OBSERVER_STREAM=<relay>`, `NHL_PROFILE_NAME=<name>`, `NHL_OBSERVER_MODE=<mode>`.
  - The copy reaches the match with no user input: it walks its own menus.
  - Blaze shows an observer session only its ticket's game, in every game list and room member list.
- **C5. Launcher URL: withdrawn.** The user ruled out starting a separate game copy to watch. Players watch in the game (C8) or by website Watch (C10), which joins their running game.
- **C6. Rink feed.**
  - An observer copy with `NHL_RINK_FEED=<match server URL>` and `NHL_RINK_FEED_KEY` posts `POST /api/rink/<gameId>` once a second, header `X-Rink-Key`.
  - Body: `{"t":<relay tick of the first sample>,"hz":10,"samples":[{"puck":[x,y,z],"players":[[side,num,x,y],...],"score":[h,a],"period":p,"clock":s},...]}`.
  - The match server serves `GET /api/rink/<gameId>/stream` as SSE.
- **C7. Observer slot.**
  - Blaze gives an observer `mSlotId` = capacity−1, or 12 with `ObserverAliasSlot: true` (A2-12).
  - A player is never given an observer's index. While an observer holds capacity−1, the game has one place fewer for players.
- **C8. In-game spectating** (a player watches from the game they already have open).
  - **Spectate join.** A signed-in player who is in no game and sends JoinGame (same protocol version) for an IN_GAME game gets a spectate join, when that game takes observers (relay with an input stream, observers on, and C1's checks pass).
    - The session goes into the game's observer collection, under the cap, with every exclusion an '@' observer has (fences, hidden from rooms, presence and players, messages go nowhere).
    - Blaze answers JOINED_GAME and sends C1's IN_GAME sequence: setup as the lobby was, then the state changes once its CONNECTED completes its join.
    - Its own roster entry is named '@'+gamertag. Its session and account stay the player's.
    - If the game stops taking observers between the check and the join, the answer is GAMEMANAGER_ERR_GAME_FULL.
  - **Connection details.** That NotifyGameSetup alone carries these extra game attributes:
    - `RSOBS`: a token in C1's format for the name '@'+gamertag, minted inside Blaze;
    - `RSREL`: the relay stream address;
    - `RSDLY`: the delay in seconds (always 0);
    - `RSMODE`: teamplay, versus or hut.

    The relay admits that hello as any other. Blaze does not check its address, since the session is already signed in.
  - **Finding live games.**
    - A lobby room's game list already shows its members' games in any state.
    - Criteria game lists now also list IN_GAME games that take spectators, while full or started games stay out otherwise.
    - Whether the client hides IN_GAME entries itself was not traced on the server side (left to the game agent: GameBrowserGameData.mGameState is IN_GAME for these).
  - **Leaving.** RemovePlayer of its own session takes it out of the observers. NotifyPlayerRemoved goes to it alone.
    - The relay drops its stream and refuses its token after that (`NO expired`), through `ObserverStream.Revoke`, which works for relays in Blaze's process only.
    - The session is a normal player's again. A disconnect does the same.
  - **Watchers.** C2 lists such spectators by gamertag, without the '@', since their session name is the gamertag.
  - **Website Watch (the game's RequestSpectate).** The game fakes an accepted invite whose XNKID holds the Blaze game id big-endian in both 4-byte halves, with no online-peer bit and no host address. Its stock invite handling then joins.
    - HYPOTHESIS: that join is GameManager JoinGame, and its `mGameId` is one half of the XNKID.
    - Blaze finds the game by `GetServerGame(mGameId)`, then by inviter, then by `FindByXnetSession`, and then by the byte-swapped `mGameId` (one half read little-endian).
    - With the game found, the C8 spectate test runs as for a lobby JoinGame. Blaze checks neither the XNKID flags nor the host address.
- **C11. Revoke on node relays** (the node agent called it C10).
  - Blaze to node, on the node link: `{"t":"revoke","uuid":"<game uuid>","name":"<observer name>"}`. It has no id and gets no reply, and goes only to the node that runs that game. It is sent whenever an observer leaves (`Observers.Leave`), alongside the in-process `ObserverStream.Revoke`.
  - Node to relay, on stdin: `{"cmd":"revoke","name":"<observer name>"}`. The relay closes that observer's stream and refuses its token from then on (`NO expired`). It replies on stdout with `{"ev":"revoked","name":"<observer name>"}`. A revoke without a string name answers `{"ev":"error","msg":...}`.
- **C9. Spectating in the game's own menus.**
  - `RSWCH` (a game attribute) is the number of observers in the game, minted copies included.
    - Blaze sets it whenever an observer joins or leaves, and every member's client hears it as a NotifyGameAttribChange.
    - It is absent until a game's first observer.
    - HYPOTHESIS: stock clients ignore attributes they do not know.
  - In players' game lists (criteria lists and lobby room lists), a match in progress that takes spectators carries these extra attributes in its list entry only. The game's name and its own attributes are unchanged.
    - `RSLIVE` = "1";
    - `RSMODE`;
    - `RSWCH`.
  - Team names are not sent: Blaze has none. A club game's club names are in its database, and could be added if wanted.
- **C2b. Spectatable games.** `GET /<ApiServerIdentifier>/spectatable` with C2's header returns `{"<gameId>": {"delay": 0, "mode": "teamplay|versus|hut", "watchers": ["gamertag", ...]}}`.
  - It lists every game the in-game lists offer as watchable (C8's test), watched or not.
  - `watchers` holds C8 spectators only, by gamertag. Minted copies (C1) have no gamertag; C2 still lists them.
  - C1 and C2 are unchanged.
- **C10. Website Watch** (documentation/online/spectating-design.md; branch exp/spectate-web).
  - The website sends `POST /api/spectate {"gameId"}` with the viewer's website session. The match server keeps one request per account for 60 s.
  - The viewer's open, online game long-polls `GET /api/spectate/pending?wait=25` with its account token (`src/online/spectate_remote.cpp`), hands the request to C9's `nhl::observer::RequestSpectate(gameId)`, and reports `joined|busy|not_online|failed` with `POST /api/spectate/ack`.
  - The join itself is C8's "Website Watch" path. The website follows the outcome through `GET /api/spectate/status`.
  - A copy started with `NHL_OBSERVER=1` never polls.
- **Node path (rinkside-node, branch exp/spectate-node).** Not a numbered contract: the node side of C1-C3 and C11.
  - The node starts each relay with `--game-id <reserve game_id>` (left out when 0), and the relay inherits `NHL_DEDICATED_OBSERVER_KEY` from the node's environment (`relay.env` overrides). It must equal Blaze's ObserverKey.
  - Relay stdout `{"ev":"observer_hello","name","ip"}` goes up the link as `{"t":"observer_hello","uuid","name","ip"}` (matches NodeLink.cs). Dropped when the link is down.
  - Revoke is C11: the node writes the link's `revoke` to that game's relay stdin.
- **Not in the contract:** NHL_VERSUS_REPEAT. It is each copy's own env, and Blaze never sees it, so the mint answer cannot carry it. Whoever starts the observer copy must give it the same value as the players' copies (the rig passes one `-Env` to all three).
