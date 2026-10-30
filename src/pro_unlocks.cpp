// EA SPORTS Hockey League pros (and Be A Pro): everything open from the start.
//
// Attribute XP. A pro's XP per category (Offense, Defense, Athleticism) is the
// game's total, sub_82A392B0(level, ?, full, out[3]): with `full` set, 500 (a
// constant in the code) plus the XP of every progression level reached (sub_82A5E638,
// from fe/resource_kernel/xp.brk); without it, one level's XP added to out[] (a level
// up adds it to the pro's pool). The pool kept with each pro starts at 500
// (sub_82966270, while it is still 0). Every pro, skater or goalie, gets kPoolXp per
// category whatever its level: the total is kPoolXp, a level adds nothing and a new
// pool starts at kPoolXp, so every copy the game keeps (the total, the pro's pool, the
// Edit Attributes table filled from it) agrees. Pools saved with other values (level
// XP, an older build's bonus) are set to kPoolXp as the screen opens; a pro that had
// spent more than that gets "You do not have the correct amount of XP..." once and the
// game resets its upgrades.
//
// Hockey Shop. One unlock store (singleton at 0x82BDD2D0) holds two item sets:
//   163 entries: 0..122 boosts (41 kinds x +3/+5/+7), 123..149 boost slots (9
//     equipment types x 3, sub_82BC1740), 150..162 max boosts. Unlocked when
//     +132[i] or +722[i] is 1 or a voucher was redeemed on it (+885[i]).
//   132 entries (+0[i] or +590[i]): the other shop items.
// The shop screens and the equipped-boost check (sub_82958E68, which empties slots
// holding something locked) ask three functions, made to answer "unlocked":
//   sub_82BC2B48(store, item)        a boost / max boost
//   sub_82BC2B98(store, type, slot)  a boost slot
//   sub_82BC2238(store, item)        one of the 132 items
// Locked slots otherwise ask for Super Star level or Xbox marketplace vouchers.

#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {

constexpr uint32_t kGameStartXp = 500;
constexpr uint32_t kPoolXp = 2500;

}  // namespace

// A pro being stored (sub_82966270(owner, 1, pro, slot, ...)): its record, 604 bytes
// at owner + 0x10000 - 30072 + 4 + 604 * slot (slot -1: the current one, the int at
// the array's start), keeps the XP per category at +568/+572/+576. A new pro's (all 0)
// start at kPoolXp instead of the game's 500.
REX_EXTERN(__imp__sub_82966270);
extern "C" REX_FUNC(sub_82966270) {
  const uint32_t owner = ctx.r3.u32, slot = ctx.r6.u32;
  const bool store = ctx.r4.s32 == 1;
  uint32_t pool = 0;
  if (store) {
    const uint32_t records = owner + 0x10000 - 30072;
    const int32_t index = int32_t(slot) == -1 ? int32_t(REX_LOAD_U32(records)) : int32_t(slot);
    if (index >= 0 && index <= 15) pool = records + 4 + 604 * uint32_t(index) + 568;
  }
  const bool fresh = pool && !REX_LOAD_U32(pool) && !REX_LOAD_U32(pool + 4) && !REX_LOAD_U32(pool + 8);
  __imp__sub_82966270(ctx, base);
  if (!fresh) return;
  for (uint32_t i = 0; i < 3; ++i)
    if (REX_LOAD_U32(pool + 4 * i) == kGameStartXp) REX_STORE_U32(pool + 4 * i, kPoolXp);
}

// A pro's XP per attribute category: the full total is kPoolXp, a level adds none.
REX_EXTERN(__imp__sub_82A392B0);
extern "C" REX_FUNC(sub_82A392B0) {
  const bool full = (ctx.r6.u32 & 0xFF) != 0;
  const uint32_t out = ctx.r7.u32;
  uint32_t before[3];
  for (uint32_t i = 0; i < 3; ++i) before[i] = REX_LOAD_U32(out + 4 * i);
  __imp__sub_82A392B0(ctx, base);
  if (full && ctx.r4.s32 == -1) return;  // nothing written
  for (uint32_t i = 0; i < 3; ++i) REX_STORE_U32(out + 4 * i, full ? kPoolXp : before[i]);
}

// The Edit Attributes screen fills its XP table (sub_82ABC138) from the pros' pools.
// The pros (positions 0..5) are the owner's (0x83BC8564 -> owner) records above; each
// pool is the category's total and the XP spent is kept apart (+580...), so setting
// the totals to kPoolXp first gives every position the same pool, also one saved with
// level XP in it.
REX_EXTERN(__imp__sub_82ABC138);
extern "C" REX_FUNC(sub_82ABC138) {
  constexpr uint32_t kOwnerPointer = 0x83BC8564, kPositions = 6;
  if (const uint32_t owner = REX_LOAD_U32(kOwnerPointer)) {
    const uint32_t records = owner + 0x10000 - 30072;
    for (uint32_t p = 0; p < kPositions; ++p) {
      const uint32_t pool = records + 4 + 604 * p + 568;
      for (uint32_t i = 0; i < 3; ++i) {
        const int32_t xp = int32_t(REX_LOAD_U32(pool + 4 * i));
        if (xp > 0 && xp != int32_t(kPoolXp) && xp < 1000000) REX_STORE_U32(pool + 4 * i, kPoolXp);
      }
    }
  }
  __imp__sub_82ABC138(ctx, base);
}

// A boost or max boost (0..162): unlocked.
extern "C" REX_FUNC(sub_82BC2B48) {
  ctx.r3.u64 = (ctx.r4.s32 >= 0 && ctx.r4.s32 < 163) ? 1 : 0;
}

// A boost slot (equipment type 0..8, slot 0..2): unlocked.
extern "C" REX_FUNC(sub_82BC2B98) {
  ctx.r3.u64 = 1;
}

// One of the 132 other shop items: unlocked.
extern "C" REX_FUNC(sub_82BC2238) {
  ctx.r3.u64 = (ctx.r4.s32 >= 0 && ctx.r4.s32 < 132) ? 1 : 0;
}
