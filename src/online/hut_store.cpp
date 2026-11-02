// HUT store: packs are bought with coins only.
//
// Each pack of the store had two buy options, its coin price ("1500") and a Microsoft Points
// one ("1500 ()": the points glyph does not render). The store page sets the pack's
// DISABLE_MONEY_PURCHASE flag (sub_82FAE690 twice, sub_82FB5B30 once: the only callers)
// from: the pack's u32 +160 == 1, or its entitlement (u64 +1568) set, or else
// !sub_82F74128(marketplace, pack type +1516). sub_82F74128 looks the pack type (1..86) up in
// the game's own table of Marketplace offers and asks the content manager whether that offer
// is there. There is no Marketplace on PC, so it answers "no offer": money purchase is off for
// every pack and only the coin option is left.

#include <rex/hook.h>
#include <rex/types.h>

// sub_82F74128(r3 = store context, r4 = pack type): true if the pack's points offer exists.
extern "C" REX_FUNC(sub_82F74128) {
  (void)base;
  ctx.r3.u64 = 0;
}
