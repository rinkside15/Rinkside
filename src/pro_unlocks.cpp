// EA SPORTS Hockey League pros (and Be A Pro): everything open from the start.
//
// Attribute XP. A pro's XP per category (Offense, Defense, Athleticism) is the
// game's total, sub_82A392B0(level, ?, full, out[3]): with `full` set, 500 (a
// constant in the code) plus the XP of every progression level reached (sub_82A5E638,
// from fe/resource_kernel/xp.brk); without it, one level's XP added to out[]. Every
// copy of it gets kBonusXp on top: the full total, the pool kept with each pro
// (sub_82966270) and the Edit Attributes screen's table (sub_82ABC138). They must all
// agree: accepting upgrades checks the screen's XP against the total and otherwise
// resets the pro's XP ("You do not have the correct amount of XP..."). The game's own
// values stay below kNaturalMax (about 3000 at the top level), so a copy below it has
// not had the bonus yet; one above it keeps at least kBonusXp - kNaturalMax after any
// spending (maxing every attribute costs far less). Attribute caps still apply.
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

constexpr int32_t kBonusXp = 500000;
constexpr int32_t kNaturalMax = 50000;

// The game's value with the bonus added, once.
uint32_t WithBonus(uint32_t xp) {
  return int32_t(xp) < kNaturalMax ? xp + uint32_t(kBonusXp) : xp;
}

}  // namespace

// A pro being stored (sub_82966270(owner, 1, pro, slot, ...)): its record, 604 bytes
// at owner + 0x10000 - 30072 + 4 + 604 * slot (slot -1: the current one, the int at
// the array's start), keeps the XP per category at +568/+572/+576; the game sets them
// to 500 only while all are 0 and adds each level's XP later: pros made before this
// build get the bonus here.
REX_EXTERN(__imp__sub_82966270);
extern "C" REX_FUNC(sub_82966270) {
  const uint32_t owner = ctx.r3.u32, slot = ctx.r6.u32;
  const bool store = ctx.r4.s32 == 1;
  __imp__sub_82966270(ctx, base);
  if (!store) return;
  const uint32_t records = owner + 0x10000 - 30072;
  const int32_t index = int32_t(slot) == -1 ? int32_t(REX_LOAD_U32(records)) : int32_t(slot);
  if (index < 0 || index > 15) return;
  const uint32_t pool = records + 4 + 604 * uint32_t(index) + 568;
  for (uint32_t i = 0; i < 3; ++i) REX_STORE_U32(pool + 4 * i, WithBonus(REX_LOAD_U32(pool + 4 * i)));
}

// A pro's XP per attribute category: the full total gets the bonus.
REX_EXTERN(__imp__sub_82A392B0);
extern "C" REX_FUNC(sub_82A392B0) {
  const bool full = (ctx.r6.u32 & 0xFF) != 0 && ctx.r4.s32 != -1;
  const uint32_t out = ctx.r7.u32;
  __imp__sub_82A392B0(ctx, base);
  if (!full) return;
  for (uint32_t i = 0; i < 3; ++i) REX_STORE_U32(out + 4 * i, WithBonus(REX_LOAD_U32(out + 4 * i)));
}

// The Edit Attributes screen's table of XP per category and position
// (sub_82ABC138(screen): +552 + 4 * category + 12 * position, 3 x 6 ints, filled
// from the pro's XP before the screen shows and spends it).
REX_EXTERN(__imp__sub_82ABC138);
extern "C" REX_FUNC(sub_82ABC138) {
  const uint32_t table = ctx.r3.u32 + 552;
  __imp__sub_82ABC138(ctx, base);
  for (uint32_t i = 0; i < 18; ++i) REX_STORE_U32(table + 4 * i, WithBonus(REX_LOAD_U32(table + 4 * i)));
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
