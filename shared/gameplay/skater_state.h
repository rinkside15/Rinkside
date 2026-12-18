#pragma once

#include <cstdint>
#include <cstdlib>

namespace nhl::skaters {
// The penalty box (sub_833FBE90: the game state 0x83C87508 + 504): per team 20 roster slots of
// 4 penalties x 12 bytes at +148 + (team * 20 + slot) * 48; the one a player serves is the
// first: +0 a flag, +1 counts toward the strength (0: a coincidental or a misconduct), +2 in
// the box, +3 its place in the team's queue of stacked penalties (0: being served), +4 time
// left. +2171 + team: how many of the team's penalties are stacked. The box's own clock
// (sub_8331A180) serves them: an ended penalty starts the team's next stacked one, or else
// gives a skater back (sub_8330BEA0); a power-play goal ends the shortest one (sub_8331AB60).
inline constexpr uint32_t kPenaltyBox = 0x83C87508 + 504;
inline uint32_t Penalty(int team, int slot) { return kPenaltyBox + 148 + uint32_t(team * 20 + slot) * 48; }

inline bool Trace() {
  static const bool on = [] { const char* v = std::getenv("NHL_3V3_TRACE"); return v && *v == '1'; }();
  return on;
}
}  // namespace nhl::skaters
