#include <atomic>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guard_helpers.h"

// --- A team-for-side ActionScript native (GM Connected draft, 0.30.0: koi) ---
// sub_82AB7010(side) asks the service u32[0x83BD0974] (sub_829C3B58) for an object (its vtable +24)
// and calls that object's +116 with the side, with no null check; its sibling sub_82AB70F8 makes the
// same +24 call and does check for null, so the game expects it to be empty at times. A null object
// reads a null vtable (guest page zero is readable) and calls address 0: "[FATAL] Call to invalid or
// unregistered function at guest address 0x00000000", guest lr 82AB7080, during a 32-team GM Connected
// draft. With no object (or no +116) the native now answers 7777, its own "no team" answer.
// The function is done here instruction for instruction (one guest context through its calls, its
// 112-byte frame) with the check added: a first version called +24 an extra time to check it, which
// is not a plain getter - it made every menu that asks (Play Now, Settings, Customize) several times
// slower (menu_bench: Play Now 569 -> 3047 ms).
// NHL_TEAM_SOURCE_GUARD=0 runs the original; NHL_TEST_NULL_TEAM_SOURCE=<n> (rig): the n-th call sees
// no object.

REX_EXTERN(__imp__sub_82AB7010);
extern "C" REX_FUNC(sub_82AB7010) {
  static const bool guard = !nhl::guards::Env("NHL_TEAM_SOURCE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_TEAM_SOURCE"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const int n = calls.fetch_add(1) + 1;
  if (n == 1) REXLOG_INFO("[null-guard] team-for-side native first called (side {}, from {:08X})", ctx.r4.s32, uint32_t(ctx.lr));
  if (!guard) {
    __imp__sub_82AB7010(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 112);
  c.r30.u64 = ctx.r4.u64;  // the side
  auto answer = [&](uint32_t v) { ctx.r3.u64 = v; };
  sub_8289F5B0(c, base);                       // the front-end service
  if (nhl::guards::CallVirtual(c, base, 32) & 0xFF) return answer(0);
  sub_829C3B58(c, base);
  nhl::guards::CallVirtual(c, base, 32);
  sub_829C3B58(c, base);
  uint32_t source = nhl::guards::CallVirtual(c, base, 24);  // the team source
  const bool injected = test > 0 && n == test;
  if (injected || !source || !REX_LOAD_U32(source) || !REX_LOAD_U32(REX_LOAD_U32(source) + 116)) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] team-for-side native (side {}, from {:08X}): no team source {:08X}{}; answered 7777",
                  ctx.r4.s32, uint32_t(ctx.lr), injected ? 0u : source, injected ? " (test)" : "");
    return answer(7777);
  }
  c.r4.u64 = c.r30.u64;
  const uint32_t team = nhl::guards::CallVirtual(c, base, 116);  // r29
  c.r29.u64 = team;
  c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
  sub_8297CA50(c, base);
  if (!(c.r3.u32 & 0xFF)) {
    c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
    sub_8297CAB0(c, base);
    if (!(c.r3.u32 & 0xFF)) return answer(team);
  }
  sub_82FC9240(c, base);
  const uint32_t id = REX_LOAD_U32(c.r3.u32 + ((c.r30.u32 + 12) << 2));
  c.r31.u64 = id;
  c.r3.u64 = id;
  sub_829C7E00(c, base);
  if ((c.r3.u32 & 0xFF) || int32_t(id) == 130000) return answer(7777);
  answer(team);
}

// --- The team-for-side setter, sub_82AB7250(side r4, team r5) (2026-11-28 review: an abort at guest
// lr 82AB72D0 and a 0.31.9 AV in sub_82AB7250, same caller chain) ---
// The getter's sibling: the same +24 team source, then (unless u8[u32[0x83BD72A0] + 88] is set)
// stores the team in the side table (sub_82FC9240's u32[12 + side]) and calls the source's +16 with
// (side, team), with no null check. Without a source the +16 call is skipped (nothing to tell); the
// table store and the tail (the "changed" flag u8[0x83BDE264]) still run. Native, instruction for
// instruction, so +24 (not a plain getter, see above) runs once. NHL_TEAM_SOURCE_GUARD=0 runs the
// original; NHL_TEST_NULL_TEAM_SETTER=<n> (rig): the n-th call sees no source.
REX_EXTERN(__imp__sub_82AB7250);
extern "C" REX_FUNC(sub_82AB7250) {
  static const bool guard = !nhl::guards::Env("NHL_TEAM_SOURCE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_TEAM_SETTER"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const int n = calls.fetch_add(1) + 1;
  if (n == 1)
    REXLOG_INFO("[null-guard] team-for-side setter first called (side {}, team {}, from {:08X})", ctx.r4.s32,
                ctx.r5.s32, uint32_t(ctx.lr));
  if (!guard) {
    __imp__sub_82AB7250(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 112);
  c.r31.u64 = ctx.r4.u64;  // the side
  c.r30.u64 = ctx.r5.u64;  // the team
  sub_829C3B58(c, base);
  const uint32_t source = nhl::guards::CallVirtual(c, base, 24);  // r29
  c.r29.u64 = source;
  if (!REX_LOAD_U8(REX_LOAD_U32(0x83BD72A0) + 88)) {
    sub_833E53B8(c, base);
    if (c.r3.u32 & 0xFF) {
      sub_82FC9240(c, base);
      if (c.r3.u32) REX_STORE_U32(c.r3.u32 + ((c.r31.u32 + 12) << 2), c.r30.u32);
    }
    const bool injected = test > 0 && n == test;
    if (injected || !source || !REX_LOAD_U32(source) || !REX_LOAD_U32(REX_LOAD_U32(source) + 16)) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 8)
        REXLOG_WARN("[null-guard] team-for-side setter (side {}, team {}, from {:08X}): no team source {:08X}{}; "
                    "not told",
                    c.r31.s32, c.r30.s32, uint32_t(ctx.lr), injected ? 0u : source, injected ? " (test)" : "");
    } else {
      c.r3.u64 = source;
      c.r4.u64 = c.r31.u64;
      c.r5.u64 = c.r30.u64;
      nhl::guards::CallVirtual(c, base, 16);
    }
  }
  // The tail: any of three front-end states sets the "changed" flag.
  bool changed = false;
  for (auto check : {sub_82986CC8, sub_82986D18, sub_8297C848}) {
    c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
    check(c, base);
    if ((changed = (c.r3.u32 & 0xFF) != 0)) break;
  }
  if (changed) REX_STORE_U8(0x83BDE264, 1);
  ctx.r3.u64 = c.r3.u64;
}
