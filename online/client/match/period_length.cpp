#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

#include "online/client/network/online.h"
#include "shared/runtime/guest_memory.h"
#include "shared/diagnostics/test_events.h"

using nhl::guest::GuestAlloc;
using nhl::guest::LoadBE32;
using nhl::guest::StoreBE32;

// --- Online period lengths ----------------------------------------------------------
// The online game settings (sub_831ED210) register setting 1, the period
// length, through sub_831ECC80(settings, id, count, minutes[], label keys[], ...)
// with 5/10/15/20 minutes. 3 minutes is added in front, labelled by the text
// key "3MIN" that tools/content/roster_default.py adds to the text databases.
REX_EXTERN(__imp__sub_831ECC80);
// (Also: setting 21 becomes Create Game Session's Ejections, online/client/lobby/session_settings.cpp.)
extern "C" REX_FUNC(sub_831ECC80) {
  constexpr uint32_t kPeriodLength = 1, kShort = 3;
  nhl::online::BeforeSettingRegistered(ctx, base);
  const uint32_t id = ctx.r4.u32, count = ctx.r5.u32, minutes = ctx.r6.u32, labels = ctx.r7.u32;
  if (id == kPeriodLength && count == 4 && minutes && labels && LoadBE32(base + minutes) == 5) {
    // The list outlives the call: one copy, made once.
    static const uint32_t list = [&] {
      const uint32_t p = GuestAlloc(5 * 4 + 5 * 4 + 8);
      if (!p) return 0u;
      StoreBE32(base + p, kShort);
      std::memcpy(base + p + 4, base + minutes, 4 * 4);
      StoreBE32(base + p + 20, p + 40);
      std::memcpy(base + p + 24, base + labels, 4 * 4);
      std::memcpy(base + p + 40, "3MIN", 5);
      return p;
    }();
    if (list) {
      ctx.r5.u64 = 5;
      ctx.r6.u64 = list;
      ctx.r7.u64 = list + 20;
    }
  }
  __imp__sub_831ECC80(ctx, base);
}

// --- Test rigs: short periods ---------------------------------------------------------
// sub_83475D50(period) is the length of a period on the game clock in seconds: 20 minutes,
// 5 for some overtimes. The period length setting (and Blaze's PeriodLength attribute) never
// reaches it, so an online match is three real-time 20-minute periods whatever was asked.
// NHL_TEST_PERIOD_SECONDS=<s> (test rigs only, every copy of the match alike: it is sim state)
// caps it, so a whole match fits a short run (otp_match.ps1 -PeriodMinutes).
REX_EXTERN(__imp__sub_83475D50);
extern "C" REX_FUNC(sub_83475D50) {
  __imp__sub_83475D50(ctx, base);
  static const int cap = [] {
    const char* v = std::getenv("NHL_TEST_PERIOD_SECONDS");
    const int s = v ? std::atoi(v) : 0;
    if (s > 0) REXLOG_INFO("[online] test periods: {} s on the game clock", s);
    return s > 0 && s < 1200 ? s : 0;
  }();
  if (cap > 0 && ctx.r3.s16 > cap) ctx.r3.s64 = cap;
  // NHL_TEST_EVENTS "end" (shared/diagnostics/test_events.h): from that tick on, every period is 1 s.
  if (const int end = nhl::test_events::PeriodCap(); end > 0 && ctx.r3.s16 > end) ctx.r3.s64 = end;
}
