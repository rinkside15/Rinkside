// EASHL 3 on 3: three skaters and a goalie a side, the whole game (a lobby Team Play session made
// with Skaters 3, src/online/session_settings.cpp; docs/eashl-3v3.md).
//
// The strength itself is the NHL's 3 on 3 overtime (src/overtime.cpp): three each, and a penalty
// gives the other team an extra skater. Here only the mode: every copy of a match decides alike,
// from the Blaze game's attributes (UpdateMatchRules), set in the lobby before the puck drops.
// NHL_3V3=1 forces it (dev, any mode).

#include <atomic>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"

namespace {

std::atomic<bool> g_session{false};  // the joined Blaze game says Skaters 3

bool Forced() {
  static const bool on = [] { const char *v = std::getenv("NHL_3V3"); return v && *v == '1'; }();
  return on;
}

}  // namespace

namespace nhl::online {

bool ThreeOnThree() { return Forced() || g_session.load(std::memory_order_relaxed); }

void SetThreeOnThreeSession(bool on) {
  if (g_session.exchange(on) != on) REXLOG_INFO("[3v3] session: {} skaters a side", on ? 3 : 5);
}

}  // namespace nhl::online

// ION_GameSetup.IsSelectPlayNowOnBoot (sub_832F0240, a bool for the front end's scripts; the game
// reads it only at boot): true in a 3 on 3 session, so Team Play's position check (tools/ui_patch.py
// three_on_three_positions) offers C, D and one wing.
// In any Team Play session it answers only "3 on 3": the game's own value is a profile setting
// (the setup service's method +104), and passing it through blocked RD and one wing in 5 on 5
// sessions for every player who had it on.
REX_EXTERN(__imp__sub_832F0240);
extern "C" REX_FUNC(sub_832F0240) {
  if (!nhl::online::TeamPlayGame()) {
    __imp__sub_832F0240(ctx, base);
    return;
  }
  const bool on = g_session.load(std::memory_order_relaxed);
  static std::atomic<int> logged{-1};
  if (logged.exchange(on) != int(on)) {
    // The game's own value, as the native reads it (setup service u32[0x83C1C728], method +104).
    const uint32_t setup = REX_LOAD_U32(0x83C1C728);
    ctx.r3.u64 = setup;
    REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(REX_LOAD_U32(setup) + 104));
    REXLOG_INFO("[3v3] Team Play positions: {} (the game's own setting {})", on ? "C, LD, one wing, G" : "all six",
                ctx.r3.u32 & 0xFF);
  }
  ctx.r3.u64 = on ? 1 : 0;
  sub_82464AA0(ctx, base);  // the bool as the scripts' value
}

// Outdoors: the rink a game loads is its arena's stadium (sub_836110E8: the game's arena object, game
// *0x83BFE99C + 44, its stadium id at +96; 254 in practice) and the center ice its presentation's logo
// (sub_8369D298 reads game + 124 -> +124, 9999 for none). A 3 on 3 game is played in the Winter
// Classic's outdoor stadium (Heinz Field, rendering/stadium/stadium_700) with the EASHL Arena's center
// ice (centerlogo_510, EASHL's own arena 186).
namespace {
constexpr uint32_t kGame = 0x83BFE99C;
constexpr int32_t kOutdoorStadium = 700, kEashlCenterIce = 510, kPracticeStadium = 254;
}  // namespace

REX_EXTERN(__imp__sub_836110E8);
extern "C" REX_FUNC(sub_836110E8) {
  __imp__sub_836110E8(ctx, base);
  const int32_t stadium = ctx.r3.s32;
  if (!nhl::online::ThreeOnThree() || stadium < 0 || stadium == kPracticeStadium) return;
  if (stadium != kOutdoorStadium) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 4) REXLOG_INFO("[3v3] stadium {} -> {} (outdoors)", stadium, kOutdoorStadium);
  }
  ctx.r3.u64 = uint64_t(int64_t(kOutdoorStadium));
}

REX_EXTERN(__imp__sub_8369D298);
extern "C" REX_FUNC(sub_8369D298) {
  const uint32_t game = REX_LOAD_U32(kGame);
  const uint32_t look = game ? REX_LOAD_U32(game + 124) : 0;
  if (!nhl::online::ThreeOnThree() || !look) {
    __imp__sub_8369D298(ctx, base);
    return;
  }
  const uint16_t was = REX_LOAD_U16(look + 124);
  REX_STORE_U16(look + 124, uint16_t(kEashlCenterIce));
  __imp__sub_8369D298(ctx, base);
  REX_STORE_U16(look + 124, was);
}
