#include <atomic>
#include <cstdlib>
#include <mutex>
#include <set>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guard_helpers.h"

// --- A player type past its name table (custom roster, 0.31.0: GerardS0406 x2) ---
// sub_829D2918(this, r4, r5, r6) shows a player's type ("Sniper", "Standup", ...): this->vfn 464 is the
// type, this->vfn 256(r4) says goalie; the name is read from the goalie table (0x8204395C, 12-byte rows,
// 3 types) or the skater table (0x82043880, 20-byte rows, 11 types, 0 = none) at +4 and handed to the
// front end (sub_82941880's vfn 28, r4 = r5, r5 = name, r6, r7 = 1), which hashes it as a string
// (sub_827B6708). There is no range check: a roster save with a skater of type 53 read row 53, past the
// table, the float 10.0 (0x41200000) as the name: an access violation reading guest 41200000 just after
// the roster loaded ("[bagm32] team 20 has 45 players", a heavily edited roster). A type past its table
// now shows as type 0 (skater: no name; goalie: Standup), logged once per type.
// The function is done here instruction for instruction (its 128-byte frame) with the check added.
// NHL_PLAYER_TYPE_GUARD=0 runs the original; NHL_TEST_PLAYER_TYPE=<n> (rig) makes every type read n
// (with the guard off too: the check is left out, so the original fault shows).
REX_EXTERN(__imp__sub_829D2918);
extern "C" REX_FUNC(sub_829D2918) {
  static const bool guard = !nhl::guards::Env("NHL_PLAYER_TYPE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_PLAYER_TYPE"); return v ? std::atoi(v) : -1; }();
  if (!guard && test < 0) {
    __imp__sub_829D2918(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 128);
  c.r28.u64 = ctx.r3.u64;
  c.r27.u64 = ctx.r4.u64;
  c.r31.u64 = ctx.r5.u64;
  c.r30.u64 = ctx.r6.u64;
  uint32_t type = nhl::guards::CallVirtual(c, base, 464);
  if (test >= 0) type = uint32_t(test);
  c.r29.u64 = type;
  c.r3.u64 = c.r28.u64;
  c.r4.u64 = c.r27.u64;
  const bool goalie = nhl::guards::CallVirtual(c, base, 256) & 0xFF;
  sub_82941880(c, base);
  const uint32_t count = goalie ? 3 : 11, stride = goalie ? 12 : 20;
  const uint32_t table = goalie ? 0x82043880 + 220 + 4 : 0x82043880 + 4;
  if (guard && type >= count) {
    static std::mutex m;
    static std::set<uint64_t> seen;
    std::lock_guard lock(m);
    if (seen.insert((uint64_t(goalie) << 32) | type).second && seen.size() <= 16)
      REXLOG_WARN("[null-guard] player type {} past the {} table ({} types, from {:08X}): shown as type 0", type,
                  goalie ? "goalie" : "skater", count, uint32_t(ctx.lr));
    type = 0;
  }
  c.r4.u64 = c.r31.u64;
  c.r5.u64 = REX_LOAD_U32(table + type * stride);
  c.r6.u64 = c.r30.u64;
  c.r7.u64 = 1;
  ctx.r3.u64 = nhl::guards::CallVirtual(c, base, 28);
}
