#pragma once
// Match-scoped opt-in motion sharing. No audio or video.
#include <cstdint>

namespace nhl::broadcast {

// The Blaze game this console is in (0: none), from the network pump (online/client/social/chat_hooks.cpp).
void SetGame(uint64_t game_id);

// The player's choice, kept in nhl_enhancements.ini (share_rink_motion). Off by default.
bool Enabled();
void SetEnabled(bool on);

// This game currently supplies motion to a virtual spectator.
bool Streaming();

}  // namespace nhl::broadcast
