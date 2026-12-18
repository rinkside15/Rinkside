// Who an online match is waiting for: the players still watching a cutscene (they have not
// skipped it and it has not ended for them) and, after a pause or an intermission, the players
// who have not resumed yet. The chat overlay (online/client/ui/nhl_chat_overlay.cpp, DrawWaiting)
// shows their gamertags at the bottom of the screen; a name goes away when that player presses A.
//
// Fed from the sim thread by the game's own per-slot flags in the record being simulated
// (NHLInputSystem *0x83D18BE8 +0x14, 12 x {u32 flags, u8 valid}), so every copy shows the same names:
// - cutscenes: the story barrier's STORYTELLER / PRE_FACEOFF gates (online/client/netplay/story_barrier.cpp),
//   online team games. Waiting = a valid slot that shows In with Busy (still watching) or neither
//   (has not reached the cutscene); Busy alone (skipped) and In alone (ended) are done.
// - resume: the pause / intermission flow sub_829EF0F8 asks "every valid slot shows 0x4" (call
//   returning to 0x829EF200) once this copy's own entry shows it; waiting = the valid slots
//   without 0x4. Any online mode with a shared pause (Team Play, EASHL, Versus). The game asks only
//   on copies whose player has resumed, so a player sees the list after their own A press (before
//   it, the pause menu is up anyway).
// Gamertags come from the match lineups (gd = *0x83BFE99C, lineup *(gd + 0x68 + 4 x team), six
// 48-byte entries: +0 owner, 0 this copy's player or (slot + 1) << 8, +4 the gamertag).
// UI only: nothing here changes the simulation.
//
//   NHL_WAITING_PLAYERS=0   never show the list
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nhl::waiting {

enum class Kind { kNone, kSkip, kResume };

struct Name {
  std::string gamertag;
  bool self = false;  // this copy's own player
};

struct State {
  Kind kind = Kind::kNone;
  std::vector<Name> names;  // by slot
};

// Sim thread, each time the game asks: `waiting` and `valid` are slot masks (bit i = slot i).
// A report with no waiting slot clears the list.
void Report(uint8_t* base, Kind kind, uint32_t waiting, uint32_t valid);
// That wait is over (gate left or opened, everyone resumed); another kind's list stays.
void Clear(Kind kind);

// UI thread: what to show now (kind kNone when nothing). Reports stop when the wait ends, so a list
// not reported for a few frames is dropped.
State Get();

}  // namespace nhl::waiting
