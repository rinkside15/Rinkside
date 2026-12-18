// PWHL expansion: saves made before it, converted on disk at boot (documentation/game/pwhl.md).
//
// The PWHL roster widened some database fields (player ids 20 bits, team and arena ids 12, league 8) and changed some
// tables' room, and the game reads a save only on its own layout. Every roster, Season, Be a GM and Be a Pro save of
// every profile is checked once at boot (after the pre-32-team roster upgrade, offline/rosters/roster_upgrade.h) with the PWHL
// update's converter (offline/pwhl/rinksave/upgrade.cpp): each table on an older layout is rebuilt on the new one, rows,
// deleted-row chains and values kept, widened fields zero-extended. A save already on the new layout is left alone;
// one the converter refuses too (it is then not one the game can read either). The original goes to
// <user data>/save-backups/<profile>/ before the file is replaced.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace nhl::pwhl {

// (zlib stream) -> inflated bytes, at most `capacity`; empty on failure.
using Inflate = std::function<std::vector<uint8_t>(const std::vector<uint8_t>& stream, uint32_t capacity)>;
// (bytes) -> zlib stream of at most `capacity` bytes; empty on failure.
using Deflate = std::function<std::vector<uint8_t>(const uint8_t* data, uint32_t size, uint32_t capacity)>;

// Converts every save that needs it. Returns how many were converted.
int ConvertSaves(const Inflate& inflate, const Deflate& deflate);

}  // namespace nhl::pwhl
