# Blaze server: the Rust port (phase 4 of the C# to Rust server move)

The Blaze server (`tools/blazeserver`, C# .NET 8, [blaze.md](blaze.md)) moves to Rust, together with the parts it
hosts or links: Hockey Ultimate Team (`tools/zamboni/ZamboniUltimateTeam`), the game server provider
(`tools/zamboni/ZamboniGameServerProvider`, [zamboni.md](zamboni.md)) and the parts of BlazeSDK (Blaze3SDK + Tdf)
and ZamboniCommonComponents it uses. Why: memory safety at the network boundary (the 2026-11-23 code review and
this round's probes found unauthenticated packets that crash the C# server or make it allocate hundreds of MB),
plus speed, CPU and memory, measured before and after so the result can be judged.

Status (2026-11-28, round 1, groundwork): the inventory below; the TDF codec and framing
(`tools/rinkside-rs/crates/blaze-proto`, golden-tested against BlazeSDK); a black-box harness
(`tools/rinkside-rs/crates/blaze-harness`) that passes against the C# server; the C# baseline
(`crates/blaze-harness/baselines/csharp-2026-11-28-provisional.json`). No server code is ported yet.

## Where is ...

| What | Where |
|---|---|
| Every component, command and notification the server answers or sends, with TDF types | `crates/blaze-proto/fixtures/inventory.json` (written by golden-gen, by reflection over the built server) |
| Every TDF type those need (members, tags, declared types) | `crates/blaze-proto/fixtures/schema.json` |
| Golden bytes from BlazeSDK's encoder and the value trees they hold | `crates/blaze-proto/fixtures/golden.jsonl`, `tdf/*.bin`, `frames.jsonl`, `frames/*.bin` |
| The generator (C#) | `crates/blaze-proto/golden-gen/` (`Inventory.cs`, `Filler.cs`, `TdfModel.cs`, `Program.cs`) |
| TDF codec, schema, Fire frame | `crates/blaze-proto/src/tdf.rs`, `schema.rs`, `frame.rs` |
| Codec checks (golden, malformed input) | `crates/blaze-proto/src/bin/blaze-proto-check.rs` |
| Black-box checks and benchmark | `crates/blaze-harness/src/conformance.rs`, `bench.rs` (how to run: [../workflows/testing-and-rigs.md](../workflows/testing-and-rigs.md), "Blaze harness") |

All paths under `tools/rinkside-rs/` unless written out.

## 1. Inventory

### Components and commands

Read from the built server by `golden-gen` (`Inventory.cs`): the components `Program.StartCoreServer` and
`StartRedirectorServer` register, each `[BlazeCommand]` method, and whether the server implements it ("answers") or
leaves the SDK's stub, which replies `ERR_COMMAND_NOT_FOUND`. "Notifications sent" are those the server code sends
(`Notify*` helpers and `NotifyAsync` with a notification enum value). 205 of the 377 declared commands are answered,
46 notification types are sent. CardHouse (HUT) is registered only with a working database.

| Id | Component (class) | Answers | Notifications sent | Commands answered |
|---|---|---|---|---|
| 5 | RedirectorComponent (`RedirectorComponent`, port 42124 process) | 1 of 1 | - | getServerInstance |
| 9 | UtilComponent | 11 of 20 | - | fetchClientConfig, ping, localizeStrings, getTelemetryServer, preAuth, postAuth, userSettingsLoad, userSettingsSave, userSettingsLoadAll, filterForProfanity, setClientMetrics |
| 1 | AuthenticationComponent | 6 of 52 | - | listUserEntitlements2, getAccount, hasEntitlement, getTosInfo, logout, xboxLogin |
| 30722 | UserSessions (`UserSessionsComponent`) | 4 of 16 | UserSessionExtendedDataUpdate, UserAdded, UserSessionDisconnected, UserAuthenticated | updateHardwareFlags, lookupUser, lookupUsers, updateNetworkInfo |
| 21 | RoomsComponent (own types) | 13 of 13 | RoomViewAdded, RoomCategoryAdded, RoomAdded, RoomRemoved, RoomPopulationUpdated, RoomMemberJoined, RoomMemberLeft, RoomKick, RoomHostTransfer, RoomAttributesSet, MemberAttributesSet | selectViewUpdates, selectCategoryUpdates, joinRoom, leaveRoom, kickUser, transferRoomHost, createRoom, getViews, lookupRoomData, setRoomAttributes, checkEntryCriteria, toggleJoinedRoomNotifications, setMemberAttributes |
| 15 | MessagingComponent (own `ChatClientMessage`) | 2 of 2 | NotifyMessage | sendMessage, fetchMessages |
| 10 | CensusDataComponent | 2 of 4 | - | subscribeToCensusData, unsubscribeFromCensusData |
| 25 | AssociationListsComponent | 1 of 9 | - | getLists |
| 11 | ClubsComponent (own) | 50 of 50 | FindClubsAsyncNotification, GetMembersAsyncNotification | every Clubs command, plus 3310 `joinOrPetitionClub` (NHL 16 only) |
| 6 | PlaygroupsComponent (own) | 11 of 11 | 10 playgroup notifications | createPlaygroup ... resetPlaygroupSession |
| 7 | StatsComponent | 10 of 22 | GetStatsAsyncNotification, GetLeaderboardTreeNotification | getStatGroupList, getStatGroup, getStatsByGroup, getLeaderboardGroup, getLeaderboard, getCenteredLeaderboard, getFilteredLeaderboard, getKeyScopesMap, getStatsByGroupAsync, getLeaderboardTreeAsync |
| 4 | GameManager | 14 of 46 (+ getUserSetGameListSubscription, answered in `ZamboniCoreServer`) | 14 (MatchmakingFailed, GameRemoved, GameSetup, PlayerJoining, PlayerJoinCompleted, PlayerRemoved, GameAttribChange, PlayerAttribChange, GameStateChange, GameSettingsChange, GameSessionUpdated, GamePlayerStateChange, GameListUpdate, AdminListChange) | createGame, advanceGameState, setGameSettings, setPlayerAttributes, joinGame, removePlayer, startMatchmaking, cancelMatchmaking, finalizeGameCreation, resetDedicatedServer, updateGameSession, updateMeshConnection, getGameListSubscription, destroyGameList |
| 28 | GameReportingComponent | 2 of 15 | ResultNotification | submitGameReport, submitOfflineGameReport |
| 12 | GameReportingLegacyComponent | 1 of 10 | ResultNotification | submitGameReport |
| 13 | LeagueComponent | 2 of 30 | - | getLeaguesByUser, getInvitations |
| 2257 | OSDKSeasonalPlayComponent (`SeasonalPlayComponent`) | 4 of 4 | - | getSeasonConfiguration, getSeasonDetails, 6, 9 |
| 2070 | SportsSeasonsComponent | 8 of 8 | - | reportGameResult, registerMember, deregisterMember, getSeasonConfig, getCurrentSeasonInfo, getOverallSeasonInfo, getRecentGames, getDivisionSizes |
| 2069 | SportsCupsComponent | 3 of 3 | - | getCupInfo, resetCupStatus, setActiveCupId |
| 2271 | OSDKTournamentsComponent | 1 of 1 | - | getMyTournamentDetails |
| 2250 | OsdkDynamicMessagingComponent (`NewsComponent`) | 2 of 2 | - | getMessages, getConfig |
| 2251 | OsdkWebOfferSurveyComponent (`SurveyComponent`) | 1 of 1 | - | getSurveyList |
| 2249 | OSDKSettingsComponent (ZamboniCommonComponents) | 2 of 2 | - | fetchSettings, fetchSettingsGroups |
| 2268 | OsdkOnlinePassComponent (ZamboniCommonComponents) | 1 of 1 | - | fetchGates |
| 2262 | OsdkTicker2Component (`TickerComponent`) | 3 of 3 | - | registerArgs, getMessages, updateFilters |
| 2148 | CardHouseComponent (HUT, database only) | 50 of 51 | - | login ... getUserReliabilityInfo (see inventory.json) |

`preAuth` advertises components 1, 4, 5, 7, 9, 10, 11, 12, 13, 15, 21, 25, 28, 2249, 2250, 2251, 2262, 2268, 30722; the
game also calls 2069, 2070, 2148, 2257 and 2271, which are served although not listed.

### How much of BlazeSDK is needed

From `inventory.json` `summary`: 473 TDF types (structs and unions) and 116 enums are reachable from the answered
commands' requests and responses, the sent notifications and the 11 TDF-id'd report types variables carry.

| Assembly | Structs | Unions | Enums | Members |
|---|---|---|---|---|
| Blaze3SDK | 298 | 5 | 77 | 1227 |
| ZamboniUltimateTeam | 108 | 0 | 29 | 503 |
| ZamboniCommonComponents | 40 | 0 | 9 | 267 |
| blazeserver (own types: Rooms, Clubs reports, chat) | 21 | 0 | 1 | 186 |

Blaze3SDK has 821 TDF types and 172 enums: **380 of them (37%) are needed**, about 9,100 lines of their source files
(BlazeSDK + ZamboniCommonComponents). Everything else in BlazeSDK needs no port:

- **Blaze2SDK and the legacy TDF codec** (`TdfLegacyEncoder/Decoder`): Blaze 3 uses the "heat1" codec only.
- **FixedSsl** (~15k lines, the Mentalis SSL3/TLS1 stack): the core server runs without a certificate (plain TCP);
  the redirector loads one only if `CertPath` exists, and the Xbox client reaches it over XLSP without SSL. If SSL on
  the redirector is ever needed again, rustls cannot speak SSLv3/TLS 1.0 (ProtoSSL); leave it out until a client needs it.
- **Client, proxy and logging parts of BlazeCommon** (`BlazeClientConnection`, `BlazeProxyComponent`,
  `PacketDisplayAttributes`, `BlazePacket.ToString`): the harness is the only client.
- The 441 unused Blaze3SDK types, the 172 unanswered commands' types, `TimeValue` (declared, never encoded:
  see Gotchas).

What *is* needed of BlazeCommon is small: the Fire frame (`FireFrame`), the dispatch (component id -> command id ->
handler, `ERR_COMPONENT_NOT_FOUND` / `ERR_COMMAND_NOT_FOUND` / `ERR_SYSTEM` replies), notifications that wait for an
in-progress reply (`IsBusyLock`), and the error code layout (system errors `0x4000` carry no component).

### Transport

- **Ports:** redirector TCP 42124 (fixed, `Program.RedirectorPort`; a separate `RedirectorOnly` process in
  production); core TCP `CoreServerPort` (16767 / 16768 for the slots) on `ListenIp`; HTTP API on `0.0.0.0:ApiServerPort`;
  ZProtocol callbacks from the provider on `0.0.0.0:CoreServerZProtocolPort` (3939 / 3941); NodeLink on
  `ListenIp:NodeLinkPort` (3940) when `ProviderLink: NodeLink`.
- **SSL:** none on the core. The redirector peeks 11 bytes: a TLS ClientHello goes to SSL (SSLv3/TLS1.0 through
  Mentalis, newer through `SslStream`), anything else is refused when a certificate is loaded (`forceSsl` true) and
  served plain without one. Production runs it without a usable certificate.
- **Redirector answer:** `ServerInstanceInfo { ADDR = ServerAddress.IpAddress {HOST, IP, PORT}, SECU = 0 }`, the
  target from `RedirectTargetFile` (port or ip:port, read per request) else this server; host = the address the
  client reached on a loopback/LAN client, else `CoreServerIp` (`NHL_TEST_CORE_HOST` overrides).
- **Framing (Fire, BlazeSDK `FireFrame`, implemented in `blaze-proto/src/frame.rs`):** a 12-byte header: payload size
  (u16 BE), component, command, error code (top half of the 32-bit code), msg type (4 bits: 0 request, 1 reply, 2
  notification, 3 error reply) and user index (4 bits), options (4 bits: 1 JUMBO_FRAME, 2 HAS_CONTEXT, 4 IMMEDIATE, 8
  JUMBO_CONTEXT) and a 20-bit message number. JUMBO_FRAME adds 2 bytes (size bits 16-31), HAS_CONTEXT 4 (or 8 with
  JUMBO_CONTEXT). A reply copies the request header (options and context included) with its type and error set.
  Notifications have msg number 0.
- **Body:** a TDF struct (below) without the struct terminator.
- **Keepalive:** no transport keepalive. The game calls `Util.ping` (preAuth config `pingPeriod 20s`,
  `connIdleTimeout 120s`); the server records `LastPingedTime` and never reads it, so a silent connection is
  only dropped when TCP closes it.
- **Notifications:** sent on the same connection; `waitUntilFree` ones wait until the reply to the request being
  handled is out (so a reply always comes before the notifications it causes). One send lock for all connections
  (see Findings).

### TDF (what `blaze-proto` implements)

Members are `tag(3 bytes: four 6-bit characters) type(1) value`, written in tag order. Types: 0 integer (a varint: first
byte 6 bits + sign 0x40 + continuation 0x80, then 7 bits per byte; bools and enums are integers; u64 values above
i64::MAX are written as their 64-bit magnitude), 1 string (length incl. NUL, UTF-8, NUL), 2 blob, 3 struct (members then
0x00), 4 list (element type, count, elements), 5 map (key type, value type, count, pairs), 6 union (active member byte,
0x7F unset; outside lists followed by a `VALU` STRUCT tag, then the member struct), 7 variable (present byte, TDF id,
the tag again, type, value, 0x00), 8 object type (2 varints), 9 object id (type + id), 10 float (f32 BE). 11
(TIMEVALUE) is never written.

**heat1:** Blaze 3 writes a list of unions, lists or maps with element type STRUCT. Only the declared element type
tells a decoder how to read it, so blaze-proto decodes with the schema (`schema.json`); unknown members decode
self-described, as BlazeSDK does. Real case: `ReplicatedGameData.HNET` (`List<NetworkAddress>`) in every
`NotifyGameSetup`.

### The other interfaces

- **HTTP API** (`Api/Api.cs`, Kestrel, no TLS, prefix `/<ApiServerIdentifier>`, default `nhl14`): `GET /status`
  (`serverVersion`, `onlineUsersCount`, `onlineUsers`, `queuedUsers`, `activeGames`); with `ObserverKey` set,
  `POST /observers` (`{"player"}` -> ticket or 400/403/404/409/429), `GET /observers`, `GET /spectatable`, all needing
  `X-Observer-Key` (constant-time compare). Used by the deploy health check, the match server and the rigs.
- **Match server** (`MatchServerUrl`, header `X-Server-Key: MatchServerKey`, plus `X-Blaze-Slot` on slots):
  `POST /api/server/presence` every 5 s when changed, else every 20 s (`{players, rooms, games, slot, draining}`; the
  answer's `outdated` list drives refusals and sign-outs); `GET /api/server/verify?xuid&ip` (RequireVerifiedPlayers, 4
  tries); `GET /api/server/name?xuid` (KnownUsers); `GET /api/players` (leaderboard, cached 30 s) and
  `/api/players/<name>` (ranked label, 2 s); `POST /api/server/results`, `/forfeit`, `/club-game` through the retry
  queue (`ResultQueue`, files in `ResultQueuePath`, `Idempotency-Key` = match UUID, Content-Length bodies);
  `POST /api/server/telemetry` (NDJSON batches every 10 s, `TelemetryUploader`).
- **Game servers:** ZProtocol v3 to the provider (`ReserveInstance`, `DestroyInstance`, `ResetAllInstances`,
  `PlayerJoining`; callbacks `PlayerLeaving` on `CoreServerZProtocolPort`), in process when
  `StartLocalGameServerProvider`, or the node link to `rinkside-node` (`NodeLink.cs`, `NodeLinkAuth.cs`: HMAC-SHA256
  framed JSON lines; [blaze.md](blaze.md) "Game server control"). The Rust node (`crates/node`) already implements both
  ends' wire formats (`zprotocol.rs`, `auth.rs`) with golden vectors shared with Blaze.
- **PostgreSQL** (`DatabaseConnectionString`; unreachable or empty = database off, and then reports, user settings,
  clubs, known users and HUT are skipped and game ids count from 1):
  - Blaze (`Database.cs`, `Clubs.cs`, `KnownUsers.cs`, `EashlStats.cs`, `UltimateTeamHost.cs`): sequence
    `zamboni_game_id_seq`; `games`, `reports_vs`, `reports_so`, `reports_otp`, `reports_hut` (columns created on
    demand from report fields), legacy `games_l`, `reports_l`, `so_reports_l`, `otp_reports_l`, `hut_reports_l`;
    `user_settings`; `known_users`; `clubs`, `club_members`, `club_messages`, `eashl_games`; `hut_static_files`,
    `hut_reset`. About 90 query sites.
  - HUT (`ZamboniUltimateTeam`): `hut_cards`, `hut_credit_grants`, `hut_gamer_info`, `hut_general_info`,
    `hut_name_reservations`, `hut_offer_info`, `hut_squad_info`, `hut_tournaments`, `hut_trade_info`,
    `hut_version_info`, `hut_watching`, plus the static card tables loaded from `hut/Static/*.sql` (`fcc_*`). About
    190 query sites (`HutManager`, `HutTradeManager`, `UltimateDatabase`, ...).
  The port keeps the schema as is (both implementations must run against one database during the switch).
- **Config:** `zamboni-config.yml` (PascalCase YAML, every key in [blaze.md](blaze.md) "ZamboniConfig.cs") and the
  provider's `game-server-provider-config.yml`; env `NHL_DEDICATED_OBSERVER_KEY`, `NHL_TEST_CORE_HOST`,
  `NHL_TEST_PERIOD_LENGTH`, `RINKSIDE_TEST_PROGLEVEL`, `RINKSIDE_TEST_STATS`. The Rust server reads the same file
  (serde_yaml or a small hand parser; unknown keys ignored, missing keys default) so a slot can switch binaries
  without touching its config.

## 2. What the port must not carry over

From the 2026-11-23 review (Blaze sections) and this round's probes. "C# now" is the state after the fix pass merged
on `rust-port` (6ebe813, e2d6885, bc1de45 and follow-ups).

| Finding | C# now | Port rule |
|---|---|---|
| One packet nesting 100,000 structs kills the process: BlazeSDK's decoder recurses per level, `STATUS_STACK_OVERFLOW` (0xC00000FD), before sign-in (harness probe) | **open** | bounded depth (blaze-proto `Limits.max_depth` 32) |
| A 15-byte header claiming 256 MiB (JUMBO_FRAME) makes the server allocate it before reading anything (`ProtoFireConnection.ReadPacketAsync`; up to 4 GiB; harness probe: private bytes +256 MiB) | **open** | refuse by header (`Header::parse` `max_payload`), before allocation |
| A blob/string length is allocated before reading (`new byte[len]`, `TdfStreamExtensions.ReadTdfBlob`) | open | every length and count checked against the bytes left |
| Decode errors return a half-filled request instead of failing; unknown base types silently stop decoding | open | strict errors |
| One global send lock (`ProtoFireConnection.semaphoreSlim` is static): one slow reader stalls every connection's sends | open | per-connection writer task with a bounded queue; a full queue drops the connection |
| No idle timeout (`LastPingedTime` never read) | open | drop after `connIdleTimeout` (120 s) without traffic |
| GameManager calls from connections outside the game or not signed in (review blaze-games#0) | fixed (members only; `ERR_AUTHENTICATION_REQUIRED` without sign-in; harness check) | keep, enforce roles by default |
| Legacy report attribute names pasted into SQL (blaze-data#0, critical) | fixed (e2d6885) | parameters only; column names from a fixed allow-list |
| HUT: a connection with no player acts as user 0 and skips card ownership (hut-components#0, hut-logic#0, critical) | fixed (bc1de45) | no request handled without a signed-in player, ownership in every query |
| One report decides a ranked result; reports for unknown games accepted; club ids from the report (blaze-data#1-4) | fixed in part (e2d6885) | results only from both participants' own lines (Enforce semantics by default) |
| Any number of games per player; a disconnect leaves only one (blaze-games#4) | see ledger g08a | one game per player, all memberships dropped on disconnect |
| Deferred by the fix pass (`_reviews/fix/LEDGER.md` g08a): join flags, verified sign-in binding, mesh-report forfeits, room address broadcast, room invite password bypass, any sender can message any playgroup/room, kicking an offline target throws | open | design them in, do not port the behaviour |
| `CancelMatchmakingAsync` throws when there is no search ([blaze.md](blaze.md) Gotchas) | open | answer an error |

## 3. Planned crates

All in `tools/rinkside-rs/crates`, one binary for both roles as today.

| Crate (package) | Role |
|---|---|
| `blaze-proto` (`rinkside-blaze-proto`) | **done this round**: TDF values, codec, schema, Fire frame. Next: typed structs generated at build time (`build.rs`) from `fixtures/schema.json`, so handlers use `struct PreAuthResponse` instead of tag strings; nothing generated is committed |
| `blaze-net` | accept loop (tokio), per-connection reader and bounded writer, redirector role, dispatch table (component, command) -> handler, error replies, notification ordering after replies, idle timeout, connection limits |
| `blaze-core` | sessions, players, games, matchmaking, rooms, playgroups, observers, slots/drain, presence, telemetry, results queue; the policy rules (`BlazePolicy`) |
| `blaze-db` | PostgreSQL (tokio-postgres): the same tables, parameterized queries only, the game id sequence; off when unreachable |
| `blaze-hut` | Ultimate Team (CardHouse, Online Seasons) on `blaze-db` |
| `blaze-links` | match server client (reqwest or ureq on a blocking pool), ZProtocol and node link (reuse `crates/node`'s `zprotocol.rs` / `auth.rs` code by moving them to a shared crate) |
| `blazeserver` (`rinkside-blaze`) | the binary: config (same YAML), logging (same file names under `logs/`), HTTP API (axum or hyper: `/status`, observers) |
| `blaze-harness` (`rinkside-blaze-harness`) | **done this round**: the checks and the benchmark, unchanged for both implementations |

The in-process game server provider is not ported: production uses it today (`StartLocalGameServerProvider: true`), but
`rinkside-node` already runs relays over the node link; the port's first release keeps the C# relays behind
`rinkside-node` and drops the in-process option (decide before phase 4.5).

## 4. Phases

Each phase ends with `blaze-harness conformance` passing against the Rust server (and still against C#), and the
game rigs that cover it.

1. **4.1 Groundwork** (this round): inventory, blaze-proto + golden fixtures + malformed-input checks, harness +
   C# baseline.
2. **4.2 Typed protocol and transport:** generated typed structs (golden-checked like the values), `blaze-net`
   with redirector, util, authentication, user sessions; sign-in conformance passes; `bench` sign-in/idle numbers
   against the baseline.
3. **4.3 Games:** GameManager (create/join/matchmaking/state/mesh/forfeit), rooms, playgroups, messaging, slots and
   drain, presence, observers, the HTTP API, ZProtocol and node link. Harness: everything it checks now plus
   game-list subscriptions and observers with a stand-in relay (add checks first). Rigs: `online_test.ps1`,
   `otp_match.ps1`, `three_humans.ps1`, `versus_afk_queue.ps1`, slot switch.
4. **4.4 Data:** `blaze-db`, reports (both formats), results, clubs, stats/leaderboards, user settings, known
   users. Needs PostgreSQL for the harness (see testing-and-rigs: not started without the user's approval).
5. **4.5 Ultimate Team:** CardHouse, Online Seasons, static card tables.
6. **4.6 Switch:** run as slot b beside C# slot a (blue/green keeps matches), final baseline on a quiet machine,
   compare (`rinkside-match-harness compare csharp.json rust.json`), retire the C# server.

## 5. How it is checked

- **Codec:** `blaze-proto-check` decodes every golden case (674 cases: each answered request/response, sent
  notification and report type, default and filled with edge values, written by BlazeSDK) to the value tree the
  generator recorded from the C# object and re-encodes the identical bytes; 8 Fire frames (request, reply, error
  reply, notification, context, 64-bit context, jumbo size, jumbo with context). Then every prefix of every case,
  64 seeded mutations of each and 24 crafted attacks: no panic, every attack refused, peak heap at most 38x the input.
  Report: `out/blaze-proto/check.json`.
- **Server:** `rinkside-blaze-harness conformance` (67 checks + 2 probes, about 90 s, database off).
- **Numbers:** `rinkside-blaze-harness baseline` (see [../workflows/testing-and-rigs.md](../workflows/testing-and-rigs.md)).

### C# baseline, 2026-11-28 (provisional)

`crates/blaze-harness/baselines/csharp-2026-11-28-provisional.json`: i7-8700K (6 cores / 12 threads), 48 GB, Windows
11 build 26300, .NET 8.0.33, commit ac10c37. Median of 3 runs per client count; database off, peer hosted, a ping
every 2 s for 30 s after sign-in. Other agents were building on the machine: other processes used 14-45% of the
CPU on average (the 50-client runs the most), so latency and sign-in rate are noisy. Rerun with `--final` on a quiet
machine before judging the port.

| Metric | 50 clients | 200 clients | 500 clients |
|---|---|---|---|
| Start-up (spawn to core, API, redirector answering) | 1.15 s | 1.11 s | 1.11 s |
| Idle, no clients: working set / private | 81.9 / 25.0 MB | 82.8 / 25.0 MB | 82.8 / 25.1 MB |
| Sign-ins (all at once), errors | 50, 0 | 200, 0 | 500, 0 |
| Sign-in rate | 284 /s | 600 /s | 477 /s |
| Sign-in request latency p50 / p95 / p99 | 10.0 / 66.0 / 102.5 ms | 30.4 / 121.3 / 143.7 ms | 26.9 / 114.0 / 158.3 ms |
| Ping latency p50 / p95 / p99 (idle) | 0.26 / 0.56 / 4.07 ms | 0.23 / 0.33 / 0.54 ms | 0.22 / 0.42 / 3.25 ms |
| Server CPU during the sign-in burst | 265 ms | 859 ms | 2734 ms |
| Server CPU while idling with clients | 0.4% | 0.4% | 0.7% |
| Peak working set / peak private | 98.8 / 32.1 MB | 100.1 / 33.0 MB | 106.9 / 39.0 MB |
| Server CPU, whole run | 1.78 s | 2.80 s | 5.50 s |
| Other processes' CPU, whole run (avg) | 45.1% | 13.8% | 16.9% |

CPU percentages are of the whole machine (12 logical CPUs).

## Gotchas

- golden-gen must be built against the server it describes; rebuild it (it builds `BlazeServer.csproj` through its
  project reference) and rerun it after changing a component, then commit the fixtures. Case names carry an index,
  so one new type renames the files after it.
- BlazeSDK quirks the Rust codec reproduces: a negative zero varint (0x40) reads as i64::MIN; one trailing NUL is
  dropped from strings; a `VALU` tag after a union member byte is skipped even after 0x7F; the struct member order is
  `OrderBy(tag string)` (default comparer; all tags seen so far sort the same ordinally).
- BlazeSDK quirks it does not: BlazeSDK's own decoder loses an unset union that is the last member of a message (it
  peeks 4 bytes that are not there; golden case `NotifyGameSetup-filled`); it reads varints of any length (blaze-proto
  stops at 10 bytes); it ignores up to 3 stray bytes after a body (blaze-proto refuses them; check real game traffic
  before phase 4.2 if any client sends them).
- `TimeValue` members are never encoded by BlazeSDK (its type test checks the base type); none of the needed types has one.
- The C# server's NLog writes `logs/` beside the binary, not in the working folder.
