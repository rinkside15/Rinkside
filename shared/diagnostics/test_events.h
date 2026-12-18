// Test events: game-dev style cheats for the rigs, so a test makes what it needs happen instead of
// waiting for it (a CPU to score, three periods to run out).
//
//   NHL_TEST_EVENTS=<tick>:<op>[,<tick>:<op>...]   (',' or ';' between events)
//
// <tick> counts live-play A ticks (the sim's 60 Hz gameplay update, online/client/netplay/sim_sync_jobs.cpp sub_8340A670,
// while the play state is live: puck in play, not stopped) since the match began (a new puck object). Ops:
//   goal:home | goal:away   that team scores: the puck is put over the other net's goal line, moving
//                           in, and the game's own goal code does the rest (scorer, celebration,
//                           stats, the scorer card). Waits for live play; tried each tick until the
//                           goal handler runs (at most 120 ticks), then logged.
//   end                     the period's clock (game state 0x83C87508 +426, seconds left) drops to 1 s,
//                           and so does every later period's: the match runs out within seconds (a tie
//                           still goes to overtime and a shootout: score first).
//   log                     the puck's and both goalies' positions (RE aid).
// Everything happens on the sim thread at a fixed tick, so the copies of an online match, which must
// all set the same NHL_TEST_EVENTS, stay in lockstep. Rigs only.
//
// Example (an EASHL match that ends about 30 s into play, 1-0 home):
//   NHL_TEST_EVENTS=60:goal:home,120:end
#pragma once

#include <cstdint>

struct PPCContext;

namespace nhl {
namespace test_events {

// After each A tick (sim thread).
void AfterATick(PPCContext& ctx, uint8_t* base);

// The goal handler ran (online/client/match/scorer_banner.cpp, sub_83408820).
void OnGoalHandler();

// The period length cap set by "end" (seconds; 0: none). online/client/match/period_length.cpp sub_83475D50.
int PeriodCap();

}  // namespace test_events
}  // namespace nhl
