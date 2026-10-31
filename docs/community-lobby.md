# Community > Lobby

The game still ships EA's OSDK lobby (NHL 360-era "Community > Lobby"): a room
list, rooms with their members, chat and the games made from them, and the
game's own Create Game Session / side select / lineup screens. RinkSide
re-enables it and serves it from the Blaze server; there is no lobby UI of our
own and no second matchmaking system.

## What a player sees

1. **Community > Lobby**: the room list. A view ("RinkSide") with two
   permanent rooms, *Versus Lobby* and *Team Play Lobby*, each with its
   population, skill / DNF / type (Unranked) / mode details; Y makes a player
   room (Player Rooms category).
2. **A room**: everyone in it (sorted by gamertag), chat (LB), invite to the
   room (RB). A player who is in a game has a controller icon; selecting them
   shows that game's players and open slots; A on them offers
   **Join Game Session**. X **Create Session** opens the game's Create Game
   Session screen (the host's settings: mode, players, DNF, private, co-op /
   club rules, period length, rules).
3. **The session** is the mode's normal game setup: Versus goes to Select
   Teams (sides, Ready) and Select Jerseys; Team Play to Side Select (sides,
   the countdown) and Starting Lineups, on a dedicated game server. Leaving,
   host departure, disconnects and players joining during the countdown are
   handled by those flows as in Play a Friend / Play With Friends.

## How it works

| Piece | Where |
|---|---|
| Menu: Community kept (Lobby, Leaderboards; Player Hub and My Highlights dropped) | `tools/ui_patch.py` (`DROPPED_MENU_ITEMS`), test `tools/test_ui_patch_community.py` |
| Rooms (component 21): views, categories, rooms, members | `tools/blazeserver/Components/Blaze/RoomsComponent.cs` |
| Room chat (Messaging to component 21) | `MessagingComponent.cs` |
| A room's games: `getUserSetGameListSubscription` | `GameManager.SubscribeUserSet`, answered in `ZamboniCoreServer.cs` |
| Game browser lists (per subscription, criteria, removals) | `GameManager.cs` (`GameList`, `Listed`, `UpdateGameLobbies`) |
| Who is in which game (session data ULST, game objects 4/1) | `ServerManager.SetUserGame`, called from `ServerGame.cs` |
| Team Play's room category for the client | `UtilComponent.cs` (`OSDK_OTP_ROOM_CAT_ID`) |

Protocol, in the order the game uses it:

- At sign-in: `selectViewUpdates(1)` (the server answers, then sends
  `RoomViewAdded`) and `toggleJoinedRoomNotifications`.
- Room list: `selectCategoryUpdates(view)` -> `RoomCategoryAdded` and
  `RoomAdded` for each, after the answer; `RoomPopulationUpdated` as rooms fill.
- `joinRoom` -> `JoinRoomResponse` (view, category, room, member); then, for
  each member pair, `UserSessions UserAdded` + extended data *before*
  `RoomMemberJoined` (a member is only a Blaze id; without the user the game
  does not list them). `leaveRoom`, sign-off -> `RoomMemberLeft`; a host who
  leaves -> `RoomHostTransfer`; an empty player room -> `RoomRemoved`.
- The room screen subscribes to the room's games with
  `GameManager::getUserSetGameListSubscription` (user set = the room,
  `21/1:<room id>`); the SDK declares no response, the game wants a
  `GetGameListResponse`. Then `NotifyGameListUpdate` for that list.
- Create Session: Versus -> `createGame` (peer to peer), Team Play ->
  `resetDedicatedServer`; both carry `OSDK_roomId`, `OSDK_categoryId`,
  `OSDK_gameMode`, `OSDK_rosterVersion`. Join -> `joinGame` (JOIN_BY_BROWSING).

### What the game wants (found in its code)

Found with runtime probes (temporary `REX_FUNC` overrides logging the OSDK
lobby adaptor's calls) and the recompiled code; the guest addresses are the
NHL Legacy title's.

- The client's Rooms TDF tables (guest `0x823280F0`...) have the SDK's
  members, so the SDK's Rooms structs are used as they are.
- The room module lists a view only if all its checks pass (`sub_82E870C0`);
  one looks the view's `OSDK.sponsoredeventid` up among the sponsored events
  and hides the view when there is none (`sub_82F264D0`). So: no sponsored
  event id at all.
- OSDK metadata booleans are true only when the value starts with T/t/Y/y
  (`sub_82EABA58`): `"true"`, never `"1"`.
- `OSDK.games` on a room = Create Session (room meta `bCanCreateGame`,
  `sub_82E9EE48`); `OSDK.createrooms` on the view = Create Room;
  `OSDK.type` 1 = Unranked; `OSDK.mode` 1 = Online Versus Play, 3 = Online
  Team Play. The keys the game reads are in the table at guest `0x83A57140`.
- The room's player list asks each user for their game (`sub_832C0878`) and
  looks it up in the room's game list; Blaze keeps it in the user's session
  data object list (ULST).

## Testing

`scripts\online_test.ps1 [-Otp]` with the dev pad (see
[in-game-chat](in-game-chat.md)). The menu patch must be in the test game's
`_mods` (`py tools\ui_patch.py --game <game>` writes all menu patches).

Tested with two copies (2026-10-31):

- Room list, rooms, populations, Create Room offered; both players see each
  other in a room; leaving a room; a killed copy is taken out of its room and
  the others' list updates.
- Versus: P1 creates a session from the Versus Lobby room; P2 sees it on P1
  in the room, Join Game Session, both in Select Teams, Ready, Select Jerseys;
  the host leaving ends it for both.
- Team Play (`-Otp`): P1 creates a session from the Team Play Lobby room (a
  dedicated game server starts), P2 joins it from the room, both in Side
  Select with the countdown, pick sides, Starting Lineups.

Not tested yet: room chat (it needs the on-screen keyboard; the server routes
messages to the room), making a player room (needs a typed name), kick / ban /
host transfer from the UI, password rooms, Invite a player to this room.

## Limitations

- Rooms are not stored: a server restart empties them (players sign in
  again anyway).
- Team Play sessions need the dedicated game servers, as Play With Friends.
- The room screen still shows the "Access My Player Hub" hint (R3); the
  Player Hub is off (`ui_patch.player_hub_off`), so it does nothing.
- One view and two permanent rooms; more (per mode, per region) are a list
  in `RoomsComponent`'s static constructor.
