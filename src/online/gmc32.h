// GM Connected with 32 teams (docs/gmc-32-teams.md): the switch the changed game functions
// (gmc32_patched.gen.cpp, made by tools/gmc32_gen.py) read.
#pragma once

#include <cstdint>

// 1 while the game runs GM Connected (its leagues have 32 NHL teams), 0 in every other mode
// (offline Season, Be a GM and Be a Pro keep the game's 30). src/online/gmc32.cpp sets it.
extern "C" int nhl_gmc32;

// A team count: `a` in the game's own 30-team league, `b` in GM Connected's 32.
#define GMC32(a, b) (nhl_gmc32 ? (b) : (a))

// Dev: with NHL_GMC32_PROBE=1, the first call of each probed function is logged.
extern "C" void nhl_gmc32_probe(uint32_t function);

// GM Connected's league service is in use (32 NHL teams) / an offline league is set up (30).
extern "C" void nhl_gmc32_enter();
extern "C" void nhl_gmc32_leave();

// Dev: with NHL_GMC32_PROBE=1, logs a note (a function and two values).
extern "C" void nhl_gmc32_note(uint32_t what, uint32_t a, uint32_t b);

// The front end makes its "series" of kind `kind` (sub_82A731E0): GM Connected's turns the mode on.
extern "C" void nhl_gmc32_series(uint32_t kind);
