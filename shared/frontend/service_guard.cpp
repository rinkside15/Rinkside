// A front-end service the game makes once at boot and never again: u32[0x83B6DD58], what
// sub_8289F5B0 returns (one of the getters over the 0x83B6DD00 service table). Its maker
// sub_8316DF10 (from sub_828B0720 at boot) creates it only while the slot is null; nothing in
// the game clears the slot.
//
// 0.29.1 crash reports (13, three players with roster saves, documentation/workflows/
// crash-report-triage.md): "Call to invalid or unregistered function at guest address 0x00000000"
// in Versus team select, at sub_82A2F470's bctrl 0x82A2FA88 (vtable slot +32 of this service,
// reached from the Apt native sub_829C8410 -> sub_82A35DF0, return 0x82A36704). Guest page zero
// is readable (protect_zero off), so a null service reads a null vtable and calls address 0.
// The getter hands out the service; when the slot was set once and is null now, it is made again
// through the game's own maker, and the caller logged.
//
// Test (tools/e2e/null_guards_e2e.ps1): NHL_TEST_NULL_SERVICE=1 empties the slot once, when
// sub_82A2F470 (Versus team select) first asks; NHL_SERVICE_GUARD=0 turns the guard off, which
// then ends the way the reports did.

#include <atomic>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guard_helpers.h"

namespace {
constexpr uint32_t kService = 0x83B6DD58;
std::atomic<bool> g_seen{false};  // the slot held the service once (boot made it)
}  // namespace

REX_EXTERN(__imp__sub_8289F5B0);
extern "C" REX_FUNC(sub_8289F5B0) {
  static const bool guard = !nhl::guards::Env("NHL_SERVICE_GUARD", '0'), inject = nhl::guards::Env("NHL_TEST_NULL_SERVICE", '1');
  if (inject && (uint32_t(ctx.lr) & ~0xFFFu) == 0x82A2F000) {
    static std::atomic<bool> done{false};
    if (!done.exchange(true)) {
      REXLOG_WARN("[null-guard] test: the front-end service slot emptied (asked from {:08X})", uint32_t(ctx.lr));
      REX_STORE_U32(kService, 0);
    }
  }
  uint32_t service = REX_LOAD_U32(kService);
  if (service) {
    if (!g_seen.load(std::memory_order_relaxed)) g_seen.store(true, std::memory_order_relaxed);
    ctx.r3.u64 = service;
    return;
  }
  if (guard && g_seen.load(std::memory_order_relaxed)) {
    static std::atomic<int> logged{0};
    const uint32_t caller = uint32_t(ctx.lr);
    {
      rex::CallFrame call(ctx);
      // The getter is a leaf with no frame: the maker runs on the caller's r1, as if the caller had
      // called it (it makes its own 112-byte frame below).
      sub_8316DF10(call.ctx, base);  // the game's maker: creates the service while the slot is null
    }
    service = REX_LOAD_U32(kService);
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] the front-end service (u32[0x83B6DD58]) was null when {:08X} asked; made again: {:08X}",
                  caller, service);
  }
  ctx.r3.u64 = service;
}
