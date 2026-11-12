// Current NHL regular-season overtime: 5 minutes of 3 on 3, then the shootout.
// A penalty does not take a skater off the 3: the other team adds one (4 on 3,
// 5 on 3 with a second); a penalty that ends puts its player back (4 on 4, ...)
// until the next stoppage, which brings the teams back to 3 on 3 plus whatever
// advantage the penalties still give.
//
// The game plays the 2014-15 rule, 4 on 4. How it does it (traced with NHL_WATCH,
// src/dev_watch.cpp, on the skaters-on-ice counts):
//   game state 0x83C87508: +444/+448 skaters on ice per team (sub_83381AE8 get,
//   sub_83381B00 set); +432 an overtime phase the callers below test (2 as it
//   starts, 3 once under way)
//   sub_83311140(team)  a penalty: one skater fewer, never below 3 (a further one waits)
//   sub_8330BEA0(team)  a penalty over: one skater more, at most 5
//   sub_8331B508()      the overtime strength, at its start and at stoppages in
//                       overtime: 5 on 5 -> 4 on 4, 5 on 4 -> 4 on 3. Only the 4 on 4
//                       tie breaks call it ("5 Min then Shootout", the NHL's, and
//                       single OT 4 on 4)
//   sub_83311BA8 / sub_8331E470  back to 5 on 5 (reset, a new game)
// sub_8331B508 sets the 3 on 3 strength instead, and from then until the next reset
// a penalty at 3 skaters gives the other team a skater. 5 on 5 overtime (the
// playoffs' continuous overtime, single OT 5 on 5) never calls it: unchanged.

#include <algorithm>
#include <cstdint>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"

namespace {

bool g_three_on_three = false;  // overtime is being played the NHL's way

int Skaters(PPCContext& ctx, uint8_t* base, int team) {
  ctx.r3.u64 = uint64_t(team);
  sub_83381AE8(ctx, base);
  return int(ctx.r3.s32);
}

void SetSkaters(PPCContext& ctx, uint8_t* base, int team, int count) {
  ctx.r3.u64 = uint64_t(team);
  ctx.r4.u64 = uint64_t(count);
  sub_83381B00(ctx, base);
}

}  // namespace

// The overtime strength: 3 on 3, and the team with fewer players in the penalty
// box gets the difference on top (at most 5).
extern "C" REX_FUNC(sub_8331B508) {
  const int home = Skaters(ctx, base, 0), away = Skaters(ctx, base, 1);
  const int edge = home - away;  // the power play's size, as the counts show it now
  const int new_home = edge > 0 ? std::min(3 + edge, 5) : 3;
  const int new_away = edge < 0 ? std::min(3 - edge, 5) : 3;
  if (!g_three_on_three || new_home != home || new_away != away)
    REXLOG_INFO("[overtime] {} on {} -> {} on {}", home, away, new_home, new_away);
  const bool starting = !g_three_on_three;
  g_three_on_three = true;
  SetSkaters(ctx, base, 0, new_home);
  SetSkaters(ctx, base, 1, new_away);
  // Test: NHL_OT_TEST_PENALTY=1 starts overtime as if the away team took a penalty.
  static const bool test_penalty = std::getenv("NHL_OT_TEST_PENALTY") != nullptr;
  if (starting && test_penalty) {
    ctx.r3.u64 = 1;
    sub_83311140(ctx, base);
  }
}

// A penalty in 3 on 3 overtime: a team that has the extra skater loses it; a team at
// 3 stays at 3 and the other team adds one (up to 5; beyond that the game's own
// rule, a penalty that waits for another to end).
REX_EXTERN(__imp__sub_83311140);
extern "C" REX_FUNC(sub_83311140) {
  const int team = ctx.r3.s32;
  if (!g_three_on_three || (team != 0 && team != 1))
    return __imp__sub_83311140(ctx, base);
  const int mine = Skaters(ctx, base, team), theirs = Skaters(ctx, base, 1 - team);
  if (mine > 3) {
    SetSkaters(ctx, base, team, mine - 1);
  } else if (theirs < 5) {
    SetSkaters(ctx, base, 1 - team, theirs + 1);
  } else {
    ctx.r3.u64 = uint64_t(team);
    return __imp__sub_83311140(ctx, base);
  }
  REXLOG_INFO("[overtime] penalty: {} on {}", Skaters(ctx, base, 0), Skaters(ctx, base, 1));
}

// Back to 5 on 5 (a reset, a new game): regulation rules again.
REX_EXTERN(__imp__sub_83311BA8);
extern "C" REX_FUNC(sub_83311BA8) {
  g_three_on_three = false;
  __imp__sub_83311BA8(ctx, base);
}

REX_EXTERN(__imp__sub_8331E470);
extern "C" REX_FUNC(sub_8331E470) {
  g_three_on_three = false;
  __imp__sub_8331E470(ctx, base);
}

// EASHL 3 on 3 (src/online/three_on_three.cpp, a lobby session made with Skaters 3): the whole
// game at the overtime strength. Lines are chosen (sub_833C25B8) at every faceoff and line change;
// each time the strength is set again from the counts (sub_8331B508): a penalty that ended (4 on 4,
// 5 on 4) goes back to 3 on 3 plus what the penalties still give, and a new period's 5 on 5 (the
// reset) back to 3 on 3.
// Test: NHL_OT_TEST_START=1 plays the game with the overtime strength from the first time lines
// are chosen.
REX_EXTERN(__imp__sub_833C25B8);
extern "C" REX_FUNC(sub_833C25B8) {
  static const bool test_start = std::getenv("NHL_OT_TEST_START") != nullptr;
  const bool whole_game = nhl::online::ThreeOnThree();
  if ((test_start && !g_three_on_three) || whole_game) {
    const PPCContext saved = ctx;
    sub_8331B508(ctx, base);
    ctx = saved;
  }
  __imp__sub_833C25B8(ctx, base);
}

