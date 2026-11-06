// EASHL fights: a fight starts only when both players want it (both press Y), never because
// of a big hit or a hit on a goalie.
//
// Every fight the game sets up goes through sub_833C7BA0(player, ?, ?, opponent, reason, ...),
// which offers it: in EASHL that is the "Fight? Y" prompt in the top right corner for the
// player (or his team), and one Y started the fight with the opponent, who had pressed
// nothing. The game makes those offers by itself after some plays:
//
//   sub_83596948  a player was hit: the victim is offered a fight with the hitter (the reason
//                 comes from a table of hit types), or, when the hitter is a star player,
//                 sub_833D8DF0 looks for a teammate to offer it to instead;
//   sub_833D8DF0  after a hit, looks for a fighter near the player and offers him the fight
//                 (also the post-whistle shooter vs goalie case, reason 11, and a random one
//                 from sub_83589CF0);
//   sub_83477BA8  a hit event: reasons 13 / 15, to the victim or (sub_833D8DF0) a teammate;
//   sub_83478358, sub_834784D8  a goalie contact event: reason 21.
//
// In an EASHL game (src/online/match_rules.cpp EashlFights: a club game or Team Play with OTP
// Club Rules on) those offers are not made. The game's other offers (reasons 0, 5, 12, 20)
// are left alone: the fights both players start. The callers ignore the result
// (sub_833D8DF0 reports a fighter found either way, so its callers make no offer of their own).
//
// Every copy in a match decides the same way (fights are simulated in lockstep): the mode
// comes from the Blaze game's attributes, which all players share.

#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"

REX_EXTERN(__imp__sub_833C7BA0);

namespace {

// Return addresses of the automatic offers' calls to sub_833C7BA0 (bl + 4).
struct Source {
  uint32_t lr;
  const char *what;
};
constexpr Source kAutomatic[] = {
    {0x83596B30, "hit"},                  // sub_83596948
    {0x833D8F8C, "fighter search"},       // sub_833D8DF0 (big hits, shooter vs goalie)
    {0x83477DFC, "hit event"},            // sub_83477BA8
    {0x83478460, "goalie contact"},       // sub_83478358
    {0x8347863C, "goalie contact"},       // sub_834784D8
};

const char *Automatic(uint32_t lr) {
  for (const Source &s : kAutomatic)
    if (s.lr == lr) return s.what;
  return nullptr;
}

}  // namespace

extern "C" REX_FUNC(sub_833C7BA0) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (nhl::online::EashlFights()) {
    if (const char *what = Automatic(lr)) {
      static uint32_t logged = 0;
      if (logged < 50) {
        ++logged;
        REXLOG_INFO("[fight] EASHL: no fight offered after a {} (reason {})", what, int32_t(ctx.r7.u32));
      }
      ctx.r3.u64 = 0;
      return;
    }
    REXLOG_INFO("[fight] EASHL: fight offer, reason {} (caller {:08X})", int32_t(ctx.r7.u32), lr);
  }
  __imp__sub_833C7BA0(ctx, base);
}
