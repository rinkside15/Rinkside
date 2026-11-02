// GM Connected fixes (the league service is tools/matchserver/gmconnected.py).
//
// The first advance of a new league: an advance (sub_831746E0(r3, r4 = the league's info:
// period start day/month/year at +76/+80/+84)) plays the league from its date, the league
// calendar's day number (u32 +16 of *0x83BDC000), to the end of the period, and fails unless it
// then is the next period's start. A league that is loaded reads that date from its state 0;
// one just created never does (it stays -1), so its first advance always failed and restored.
// With no date, the advance starts on the period's start (what the server's state 0 says).

#include <cstdint>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_831746E0);
void GmcTraceAdvance(uint8_t* base, uint32_t info, bool after);  // gmc_trace.cpp

namespace {
constexpr uint32_t kCalendar = 0x83BDC000;  // the league calendar (sub_82AF8BF0)
constexpr uint32_t kToday = 16;

// Days from 1900-01-01 (the game's day numbers: 2015-09-11 is 42256) to a date.
int32_t DayNumber(int32_t year, int32_t month0, int32_t day0) {
  // days_from_civil (Howard Hinnant), 1900-01-01 = 0.
  const int32_t m = month0 + 1, d = day0 + 1;
  const int32_t y = year - (m <= 2);
  const int32_t era = (y >= 0 ? y : y - 399) / 400;
  const int32_t yoe = y - era * 400;
  const int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 693901;  // 693901: 1900-01-01 is day 0
}
}  // namespace

extern "C" REX_FUNC(sub_831746E0) {
  const uint32_t calendar = REX_LOAD_U32(kCalendar), info = ctx.r4.u32;
  if (calendar && info && int32_t(REX_LOAD_U32(calendar + kToday)) == -1) {
    const int32_t year = int32_t(REX_LOAD_U32(info + 84)), month = int32_t(REX_LOAD_U32(info + 80)),
                  day = int32_t(REX_LOAD_U32(info + 76));
    if (year > 1900 && month >= 0 && month < 12 && day >= 0 && day < 31) {
      const int32_t today = DayNumber(year, month, day);
      REX_STORE_U32(calendar + kToday, uint32_t(today));
      REXLOG_INFO("[gmc] advance: the new league's date set to {} ({}-{}-{})", today, year, month + 1, day + 1);
    }
  }
  GmcTraceAdvance(base, info, false);
  __imp__sub_831746E0(ctx, base);
  GmcTraceAdvance(base, info, true);
}
