#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

#include "online/client/network/online.h"

// --- Tuner set check -----------------------------------------------------------
// Before a match the game checks its gameplay tuner set against the server's
// (OSDK custom data) and, when it is not current, demands a download. The
// listener's "not current" (sub_82BCB3C0) and "success" (sub_82BCB360) events
// take the same arguments; every recomp player runs the shipped tuner set, so
// online the check always succeeds.
REX_EXTERN(__imp__sub_82BCB360);
REX_EXTERN(__imp__sub_82BCB3C0);
extern "C" REX_FUNC(sub_82BCB3C0) {
  if (!nhl::online::Enabled()) return __imp__sub_82BCB3C0(ctx, base);
  if (nhl::online::Trace()) REXLOG_INFO("[online] tuner set check: not current -> treated as current");
  __imp__sub_82BCB360(ctx, base);
}
// The same for a failed download (sub_82BCB480, r5 != 1; 1 is a cancel): a spectator's check
// ends there (EVENT_TUNER_DOWNLOAD_FAILURE_UNDEFINED), and its loading screen then stopped on
// "Dynamic Ratings could not be downloaded".
REX_EXTERN(__imp__sub_82BCB480);
extern "C" REX_FUNC(sub_82BCB480) {
  if (!nhl::online::Enabled() || ctx.r5.u32 == 1) return __imp__sub_82BCB480(ctx, base);
  if (nhl::online::Trace()) REXLOG_INFO("[online] tuner set download failed -> treated as current");
  __imp__sub_82BCB360(ctx, base);
}
