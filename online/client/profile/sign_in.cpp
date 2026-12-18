#include <atomic>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"
#include "shared/runtime/guest_call.h"

#include "online/client/network/online.h"
#include "shared/runtime/guest_memory.h"

using nhl::guest::StoreBE32;

// --- Sign-in: the country step ------------------------------------------------------------
// At "Connecting to the RinkSide servers" an OSDK task (sub_82E6DF78) reads the player's Live
// locale (NetConnStatus('locu') through the user object). While it is unknown ("ZZ") and the
// Live user-info request is in flight (NetConnStatus('xnfo') = '~inp'), the task waits for it,
// up to 20 s (state 1, deadline at +20), checking only the locale. That request is XLIVEBASE
// 0x5000F, which the SDK fails at once, so every sign-in sat out the full 20 s and then went on
// with the country unknown. The wait now ends once the request is no longer in flight; the
// country stays unknown, as it did after the 20 s.
static std::atomic<bool> g_sign_in_started{false};
bool nhl::online::SignInStarted() { return g_sign_in_started.load(std::memory_order_relaxed); }

REX_EXTERN(__imp__sub_82E6DF78);
extern "C" REX_FUNC(sub_82E6DF78) {
  g_sign_in_started.store(true, std::memory_order_relaxed);
  const uint32_t task = ctx.r3.u32, now = ctx.r4.u32;
  if (nhl::online::Enabled() && task && REX_LOAD_U32(task + 16) == 1) {
    PPCContext c = ctx;
    sub_82E6D870(c, base);  // the user object, as the task gets it
    const uint32_t user = c.r3.u32 ? nhl::guest::VCall(ctx, base, c.r3.u32, 20) : 0;
    c = ctx;
    c.r3.u64 = 0x786E666F;  // 'xnfo'
    c.r4.u64 = user;
    c.r5.u64 = 0;
    c.r6.u64 = 0;
    sub_82579728(c, base);  // NetConnStatus
    if (c.r3.u32 != 0x7E696E70) StoreBE32(base + task + 20, now - 1);  // not '~inp': deadline passed
  }
  __imp__sub_82E6DF78(ctx, base);
}
