#include <atomic>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guard_helpers.h"

// --- Career state set up inside its own set-up (0.31.13-0.32.x: 5 reports, 2 players, 32-team leagues) ---
// sub_82A4DC78(this, team, init) answers u8[u32[this+656] + 5395 + team]; with init set and the "set up" byte
// u8[u32[this+656] + 5396] zero it first runs the set-up sub_82A4B7F8(this, 0, 5, 1). The set-up stores that
// byte (a value sub_82B1B0B0 looks up for the player's team, or the team key past the NHL teams) and then asks
// sub_82A4DC78 with init set: a zero byte set it up again, and again, until the guest stack ran out (an access
// violation in __savegprlr_19, guest r1 701B0010). The set-up is not run again for an object whose set-up this
// thread is already inside:
// that nested ask answers from the state as it is (with a non-zero byte, the only case that ever worked, it
// never re-enters). Native, instruction for instruction (its 112-byte frame). NHL_CAREER_INIT_GUARD=0 runs the
// original; NHL_TEST_CAREER_INIT_ZERO=1 (rig) clears the byte before each set-up's nested asks would read it.
REX_EXTERN(__imp__sub_82A4DC78);
extern "C" REX_FUNC(sub_82A4DC78) {
  static const bool guard = !nhl::guards::Env("NHL_CAREER_INIT_GUARD", '0');
  static const bool test = nhl::guards::Env("NHL_TEST_CAREER_INIT_ZERO", '1');
  static thread_local uint32_t in_setup = 0;  // the object whose set-up this thread is running
  if (!guard) {
    __imp__sub_82A4DC78(ctx, base);
    return;
  }
  const uint32_t self = ctx.r3.u32, team = ctx.r4.u32;
  if ((ctx.r5.u32 & 0xFF) && !REX_LOAD_U8(REX_LOAD_U32(self + 656) + 5396)) {
    if (in_setup != self) {
      PPCContext c = ctx;
      c.r1.u64 = uint32_t(ctx.r1.u32 - 112);
      c.r3.u64 = self;
      c.r4.u64 = 0;
      c.r5.u64 = 5;
      c.r6.u64 = 1;
      const uint32_t outer = in_setup;
      in_setup = self;
      sub_82A4B7F8(c, base);
      in_setup = outer;
    } else {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 8)
        REXLOG_WARN("[null-guard] career state asked during its own set-up with its set-up byte 0 (team {}, from "
                    "{:08X}); not set up again",
                    team, uint32_t(ctx.lr));
    }
  } else if (test && in_setup == self) {
    REX_STORE_U8(REX_LOAD_U32(self + 656) + 5396, 0);  // rig: as if the set-up had stored 0
  }
  ctx.r3.u64 = REX_LOAD_U8(REX_LOAD_U32(self + 656) + team + 5395);
}
