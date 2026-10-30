// Text chat, in two rooms:
//   game    the players of an online session, from its lobby through the match.
//           The transport (src/chat_hooks.cpp) takes queued lines and sends them
//           through the game's own peer messaging, and reports lines that arrive;
//           lines are dropped when the session ends.
//   global  every signed-in RinkSide player, in the menus outside an online
//           session (not during an offline match): the match server's
//           /api/chat room (src/account.h), polled by a thread of this file.
// The chat box (renderer/core/nhl_chat_overlay.cpp) shows the current room and
// posts what the player typed to it. Every line is run through the word filter
// (src/chat_filter.h) before it is shown or sent. Nothing is written to disk or
// the log.
//
//   NHL_CHAT=0       turn chat off
//   NHL_CHAT_ECHO=1  offline test: the box is available without an online
//                    session and each line comes back from "Opponent"
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nhl::chat {

constexpr size_t kMaxLength = 96;  // characters per line

struct Message {
  std::string from;
  std::string text;  // already filtered
  bool mine = false;
  std::chrono::steady_clock::time_point at;
};

enum class Room { kNone, kGame, kGlobal };
// The room the box talks to now: the game's in an online session (or echo
// mode), else the global one in the menus when signed in, else none.
Room CurrentRoom();
// True when the chat box should be offered (there is a room).
bool Available();
// The player typed a line: filtered and sent to the current room (the game
// room shows it at once; the global room as the server takes it).
void Post(std::string_view text);
// The current room's newest messages, oldest first.
std::vector<Message> Recent(size_t max);
// Bumped on every new message and room change (lets the box notice cheaply).
uint64_t Revision();

// Transport side.
std::optional<std::string> TakeOutgoing();
void Received(std::string_view from, std::string_view text);
// Whether lines can currently be sent (in a session with a peer). Going from
// connected to not (the game / session ended) deletes every message: chat is
// only ever kept in memory, never saved or logged.
void SetConnected(bool connected);
void Clear();
bool Connected();
// A line typed now goes somewhere (connected to a game, or in the global room).
bool CanSend();

}  // namespace nhl::chat
