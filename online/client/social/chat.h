// Text chat, in two rooms:
//   game    the players of an online session, from its lobby through the match
//           and its post-game screens, until this player leaves: the Blaze
//           server relays a line to whoever is still in the game.
//           The transport (online/client/social/chat_hooks.cpp) takes queued lines and sends them
//           through the game's own peer messaging, and reports lines that arrive.
//           The game leaves its Blaze game the moment it reports the result, so a
//           game that ends during a match moves the room to the match server's
//           post-game room for that game (/api/chat with the game id: its players
//           only), polled by a thread of this file, until the player leaves the
//           post-game screens (main menu, a mode's menus, a new search or match,
//           15 min). Lines are dropped when the room closes.
//   global  every signed-in RinkSide player, outside matches only (menus, online
//           lobbies, post-game): the match server's /api/chat room
//           (online/client/profile/account.h), polled by a thread of this file. While a match,
//           offline or online, is loading or being played the room is closed:
//           not shown, no pop-ups, nothing sent. Lines that come meanwhile are
//           kept as history (in the list, never popped up).
// In an online session both rooms are open and the chat box
// (online/client/ui/nhl_chat_overlay.cpp) has a tab for each; the selected tab is
// the current room, which the box shows and posts what the player typed to. Every line is run through the word filter
// (online/client/social/chat_filter.h) before it is shown or sent. Nothing is written to disk or
// the log.
//
//   NHL_CHAT=0       turn chat off
//   NHL_CHAT_ECHO=1  offline test: the box is available without an online
//                    session and each line comes back from "Opponent"
//   NHL_CHAT_ECHO_LOG=1  with echo: log each echoed line as shown (hex), for
//                    tools/e2e/chat_accents.ps1; real chat is never logged
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nhl::chat {

constexpr size_t kMaxLength = 96;  // bytes per line (an accented letter is two)

enum class Room { kNone, kGame, kGlobal };

struct Message {
  std::string from;
  std::string text;  // already filtered
  bool mine = false;
  std::chrono::steady_clock::time_point at;  // epoch for history (never popped up)
  Room room = Room::kNone;
};

// The game room is open in an online session (or echo mode), the global one
// whenever the player is signed in and not in a match.
bool GameOpen();
bool GlobalOpen();
// A match is loading or being played, offline or online: from the loading
// screen (loadingscreenhub.big) until the online post-game menu, the main menu,
// a mode's menus or the end of a mode open, or 5 minutes pass with neither gameplay
// on screen nor a sim tick (a way out none of those mark; a copy catching up still ticks).
bool InMatch();
// A sim A tick ran (online/client/netplay/det_clock.cpp OnATick): the match is still being played.
void OnSimTick();
// A loose asset opened (shared/filesystem/loose_tree_device.cpp): marks matches starting and ending.
void OnAssetOpen(std::string_view path);
// The room the box talks to now: the selected tab when that room is open,
// else whichever is open (the game's first), else none. A new online session
// selects the game room.
Room CurrentRoom();
void Select(Room room);
// Lines ever added to a room (for the box's unread counts).
uint64_t Count(Room room);
// True when the chat box should be offered (there is a room).
bool Available();
// The player typed a line: filtered and sent to the current room (the game
// room shows it at once; the global room as the server takes it).
void Post(std::string_view text);
// A room's newest messages, oldest first (kNone: both open rooms, by time).
std::vector<Message> Recent(Room room, size_t max);
// Bumped on every new message and room change (lets the box notice cheaply).
uint64_t Revision();

// Transport side.
std::optional<std::string> TakeOutgoing();
void Received(std::string_view from, std::string_view text);
// Whether lines can currently be sent (in a session with a peer), and the Blaze
// game's id. Going from connected to not deletes every message (chat is only ever
// kept in memory, never saved or logged), unless it happens during a match: the
// match is over and the room moves to the game's post-game room (see the top).
void SetConnected(bool connected, uint64_t game_id = 0);
// The post-game room's Blaze game id, 0 when there is none.
uint64_t PostGame();
// The Blaze game this copy is in now, 0 when none (diagnostics: the desync trace and log lines).
uint64_t GameId();
void Clear();
bool Connected();
// A line typed now goes somewhere (connected to a game, or in the global room).
bool CanSend();

// "New game update available ..." once a newer RinkSide is out than the one that
// started the game (NHL_RINKSIDE_VERSION, from the launcher), and/or "The servers restart
// in N minutes" before a deploy; else "". `title` gets its heading. The server is asked
// every minute on a thread of its own, started by the first call.
std::string UpdateNotice(std::string* title = nullptr);

}  // namespace nhl::chat
