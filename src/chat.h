// In-game text chat between the players of an online session.
//
// The chat box (renderer/core/nhl_chat_overlay.cpp) posts what the player
// typed; the transport (src/chat_hooks.cpp) takes queued lines and sends them
// through the game's own peer messaging, and reports lines that arrive. Every
// line is run through the word filter (src/chat_filter.h) before it is shown
// or sent. Nothing is written to disk or the log; lines are dropped when the
// session ends.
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

// True when the chat box should be offered (an online session, or echo mode).
bool Available();
// The player typed a line: filtered, shown at once, and queued for the peers.
void Post(std::string_view text);
// The newest messages, oldest first.
std::vector<Message> Recent(size_t max);
// Bumped on every new message (lets the box notice arrivals cheaply).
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

}  // namespace nhl::chat
