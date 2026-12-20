#pragma once
// The website's 3D rink feed (rink_feed.cpp). An operator's observer copy turns it on with
// NHL_RINK_FEED; a player's game when the match server picks it (broadcast.cpp).
#include <cstdint>
#include <string>

namespace nhl::rink_feed {

// Post this game's motion to <match server>/api/rink/<game_id> with `key`; an empty key or
// game 0 stops it. Any thread.
void SetTarget(uint64_t game_id, const std::string& key);

}  // namespace nhl::rink_feed
