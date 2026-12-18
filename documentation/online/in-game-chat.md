# In-game text chat

Two rooms. **Global** is every signed-in RinkSide player, through the match
server's `/api/chat`, outside matches only: menus, online lobbies and post-game
screens. From the match's loading screen until it is over (online post-game
menu, main menu, a mode's menus) the global room is closed: no tab, no pop-ups,
nothing sent; lines that come meanwhile are kept as history. **Game** is the
players of an online game, from the lobby through the match and its post-game
screens, until the player leaves: a line reaches whoever is still there. Until
the match ends it goes through the Blaze server (the game's own messaging). The
game leaves its Blaze game the moment it reports the result, so at that moment
(the game going away during a match) the match is over, the global room opens,
and the GAME tab moves to the match server's post-game room for that Blaze game
(`/api/chat?game=<id>`, only players Blaze listed in that game, kept 15 min). It
closes, and its lines are dropped, when the player reaches the main menu or a
mode's menus, searches again, loads a new match, or after 15 min.

Enter (in the menus also T) opens a box in the lower-left corner, Enter sends,
Esc closes; the game ignores the controller while it's open. In an online game
the box has GAME and GLOBAL tabs: GAME is selected when the session starts, Tab
or a click switches, and the other tab counts lines that came meanwhile. Lines
of both rooms pop up see-through (global ones marked GLOBAL in a session) and
hide themselves 5 s after arriving; an empty box closes itself after 8 s. Names
use the sender's gamertag color.

Accents: chat takes accented letters (Latin-1: `é è ê ë à â ç ñ ü ß ...`), typed by a
keyboard that has them or with the box's accent key: **Up** turns the letter before
the cursor into its next accented form (`e é è ê ë e`), **Down** goes back. An
older build drops the accented letters it receives (`café` shows as `caf`).

F6 or the box's HIDE CHAT button stops the pop-ups (saved as `chat_hidden` in
`nhl_enhancements.ini`); Enter still opens the box with both rooms.

| Piece | File |
|---|---|
| Chat box (ImGui, Vulkan build) | `online/client/ui/nhl_chat_overlay.cpp` |
| Messages, queue, clearing | `online/client/social/chat.cpp` |
| Word filter + checks | `online/client/social/chat_filter.cpp`, `tools/tests/test_chat_filter.cpp` |
| Game-side transport (hooks) | `online/client/social/chat_hooks.cpp` |
| Server relay | `online/blazeserver/Components/Blaze/MessagingComponent.cs`, `ChatMessages.cs` |

## Privacy

Chat lives only in memory on the player's machine. It is cleared when the
player leaves the game, is never written to disk, and the text never reaches a
log: the game logs only sender and length, and the Blaze server drops messaging
packets from its log.

On the Rust servers with a Discord webhook set, every game, room, club and
global chat line (with its sender, their linked Discord account and the game
id) is posted to that webhook for moderation, including lines a mute stopped.
The webhook is the only copy. See `documentation/servers/discord-webhook.md`.

## Word filter

Chat text is only printable ASCII and Latin-1's accented letters; everything else
(other scripts such as a Cyrillic `с` in place of `c`, combining accents, zero-width
and other invisible characters, malformed UTF-8) is dropped before the filter runs,
so it can't hide a word. Each word is normalized (lowercase, accented letters read
as plain ones (`ü` -> u, `ß` -> ss), look-alikes like `0 1 ! 3 4 @ 5 $ 7` mapped
to letters, other characters dropped) and compared as runs of letters, so
repeats (`fuuuck`) and spaced-out letters (`f u c k`) are caught while `as` is
not `ass`. Words can be exact, prefixes (`word*`) or anywhere (`word**`), which
keeps `class`, `Scunthorpe`, `grape` and `Dickson` untouched. Add words in
`chat_filter.txt` next to the exe, one per line. Both sender and receiver filter.

Check: `clang-cl /std:c++20 /utf-8 /EHsc /DNHL_CHAT_FILTER_TEST /I. tools\tests\test_chat_filter.cpp online\client\social\chat_filter.cpp`.

## How it travels

The game's own chat (`SendChatToPeers` in the lobby UI) is not peer to peer: it
is a Blaze MessagingComponent `sendMessage` with a `ClientMessage` of type
`'gcht'`, text in attribute `0xFF02`, target = the game. Our Blaze server relays
it to the other players of the sender's game as `NotifyMessage` (one line per
400 ms, 200 characters).

The game's `ClientMessage` layout comes from its TDF member table (guest
`0x82327EE0`): `ATTR FLAG STAT TAG TIDS TTYP TYPE`, the target being `TTYP` +
`TIDS` (list of ids). The SDK's Blaze3 struct has a `TARG` field instead; a
message encoded with it arrives empty.

Client side, all from the network pump (`sub_82E972E8` called by
`sub_83145B10`, on the thread that services Blaze):

- **Game:** the first game in the SDK GameManager's registry
  (`u32[vcall(hub, 192) + 1400]`, 16-byte `{id, game*}` entries between `+452`
  and `+456`; `hub = u32[0x83BFA1BC]`). The lobby's game-setup service
  (`vcall(hub, 88)`) and messaging service (`'msgg'`) are torn down once the
  match is played, so neither can be used to find the game.
- **Send:** `sub_82E84A70(service, 'gcht', 0, game + 364, text)` makes the
  message, `sub_82EB8CF0(service, listener, message, 0)` submits it (flags 0: no copy back to the sender, who shows the line as it is typed; the lobby's own chat sends 2). Both only
  use `service + 24` (an allocation context that outlives `'msgg'`), which is
  saved in the lobby and passed in a stand-in service during the match. The
  reply listener is a guest object whose methods do nothing: the game calls it
  when the server answers, so it can't be null. The target must be a real game
  object; the constructor calls into it.
- **Receive:** `sub_82520218`, the SDK messaging component's `NotifyMessage`
  dispatch, which runs whether or not the game registered for it. `r4` = the
  decoded ServerMessage: payload `u32[+160]` (TYPE at `+52`, ATTR map at
  `u32[+100]`: 16-byte `{key, char*}` entries), sender NAME `char*` at `u32[+32]`.

## Testing

`scripts\e2e\online_test.ps1` runs both copies; the dev pad's `say <text>` posts a
line as if typed (`out\online-local\p<N>\pad.txt`). Offline, `NHL_CHAT_ECHO=1`
makes the box available and echoes each line back from "Opponent".
`NHL_CHAT=0` turns chat off.

`scripts\otp_match.ps1 -ChatCheck` plays a match to the end and checks the
rooms around it: global closed in play, game chat in play and on the post-game
screens, nothing for a player once they leave. The quick way is an online
shootout with a person on one copy (scored shootouts need one):
`-Shootout -ChatCheck -HandsOn 1` (`out\chat-check-1209-so4`: all PASS).
