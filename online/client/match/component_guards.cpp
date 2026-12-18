#include <atomic>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guard_helpers.h"

// --- An online match's component lookup (lobby-wide abort, 0.27.0-0.29.0: 19 reports, 4 lobbies) ---
// sub_828C20F8(object) asks the container at object +64 for a component (its vtable +8, type
// 0x317458A7) and calls the component's +12; no component answers 0. It runs in the simulation
// (from sub_828F0818's tree walk, sub_82E244D0), so with a null container every copy of a lockstep
// match called address 0 on the same tick: "[FATAL] Call to invalid or unregistered function at guest
// address 0x00000000" for the whole lobby within a second. A null object or container now answers 0,
// as for no component, on every copy alike. NHL_TEST_NULL_CONTAINER=<n> (rig): the n-th call sees a
// null container.
REX_EXTERN(__imp__sub_828C20F8);
extern "C" REX_FUNC(sub_828C20F8) {
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_CONTAINER"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const uint32_t object = ctx.r3.u32;
  const bool injected = test > 0 && calls.fetch_add(1) + 1 == test;
  if (!object || !REX_LOAD_U32(object + 64) || injected) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] component lookup on object {:08X} with no container (from {:08X}{}): none",
                  object, uint32_t(ctx.lr), injected ? ", test" : "");
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_828C20F8(ctx, base);
}

// --- Its three siblings (0.32.1: two more lobby-wide aborts, 13 reports) ---
// sub_828C2048, sub_828C20A0 and sub_828C2150 make the same lookup (container at object +64, its
// vtable +8, the same type 0x317458A7) and then call the component's +4, +8 or +16 (sub_828C2150
// passes f1 and divides the answer by float[object + 72]). The guard above only covered +12: on
// 2026-12-03 six copies of one Club Rules 3v3 match logged it and then all aborted ~30 s later at
// guest lr 828C20C8 (sub_828C20A0, the same null container). With no object or container each now
// takes its own "no component" branch, as the original does when the lookup answers 0: r3 = 0, and for
// sub_828C2150 f1 left as passed in. Only loads are added (no guest calls), so a healthy lookup runs as
// before and a null one goes the same way on every copy. NHL_TEST_NULL_CONTAINER_SIBLING=<n> (rig): the
// n-th call to any of the three sees a null container (with the guard off the container is really cleared, so
// the original's abort shows); NHL_CONTAINER_GUARD=0 runs the originals. Each logs its first call.
namespace {
bool ContainerMissing(uint8_t* base, PPCContext& ctx, const char* name, bool injected) {
  const uint32_t object = ctx.r3.u32;
  if (object && REX_LOAD_U32(object + 64) && !injected) return false;
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 8)
    REXLOG_WARN("[null-guard] component lookup {} on object {:08X} with no container (from {:08X}{}): none", name, object,
                uint32_t(ctx.lr), injected ? ", test" : "");
  ctx.r3.u64 = 0;
  return true;
}
bool ContainerGuardOn() {
  static const bool on = !nhl::guards::Env("NHL_CONTAINER_GUARD", '0');
  return on;
}
// The rig's injection and first-call log, shared by the three siblings. True when this call is the test's.
bool ContainerSiblingTest(uint8_t* base, PPCContext& ctx, const char* name, std::atomic<bool>& seen) {
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_CONTAINER_SIBLING"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  if (!seen.exchange(true))
    REXLOG_INFO("[null-guard] component lookup {} first called (object {:08X}, from {:08X})", name, ctx.r3.u32,
                uint32_t(ctx.lr));
  if (test <= 0 || calls.fetch_add(1) + 1 != test) return false;
  if (!ContainerGuardOn() && ctx.r3.u32) {
    REXLOG_WARN("[null-guard] test: component lookup {} on object {:08X} sees no container, guard off", name, ctx.r3.u32);
    REX_STORE_U32(ctx.r3.u32 + 64, 0);
  }
  return true;
}
}  // namespace

#define CONTAINER_SIBLING(addr, name)                                               \
  REX_EXTERN(__imp__sub_##addr);                                                    \
  extern "C" REX_FUNC(sub_##addr) {                                                 \
    static std::atomic<bool> seen{false};                                           \
    const bool injected = ContainerSiblingTest(base, ctx, name, seen);              \
    if (ContainerGuardOn() && ContainerMissing(base, ctx, name, injected)) return;  \
    __imp__sub_##addr(ctx, base);                                                   \
  }

CONTAINER_SIBLING(828C2048, "+4")
CONTAINER_SIBLING(828C20A0, "+8")
CONTAINER_SIBLING(828C2150, "+16")  // its f1 (the input) is left as passed in
