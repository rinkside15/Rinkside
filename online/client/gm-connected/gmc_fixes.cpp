// GM Connected fixes (the league service is online/matchserver/gmconnected.py).
//
// The first advance of a new league: an advance (sub_831746E0(r3, r4 = the league's info:
// period start day/month/year at +76/+80/+84)) plays the league from its date, the league
// calendar's day number (u32 +16 of *0x83BDC000), to the end of the period, and fails unless it
// then is the next period's start. A league that is loaded reads that date from its state 0;
// one just created never does (it stays -1), so its first advance always failed and restored.
// With no date, the advance starts on the period's start (what the server's state 0 says).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>

#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/gm-connected/gmc32.h"

// gmc32_sub_831746E0: the game's, with the 32-team change (tools/codegen/gmc32_gen.py).
REX_EXTERN(gmc32_sub_831746E0);
void GmcTraceAdvance(uint8_t* base, uint32_t info, bool after);  // gmc_trace.cpp

namespace {
constexpr uint32_t kCalendar = 0x83BDC000;  // the league calendar (sub_82AF8BF0)
constexpr uint32_t kToday = 16;
// The day a new GM Connected league begins (online/matchserver/gmconnected.py: its state 0, 2015-09-26).
constexpr uint32_t kLeagueStart = 42271;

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

// A new league's date until its first advance (see sub_831D0FF8): a guess, which that advance
// replaces with the period's start.
uint32_t g_guessed_today = 0;

extern "C" REX_FUNC(sub_831746E0) {
  const uint32_t calendar = REX_LOAD_U32(kCalendar), info = ctx.r4.u32;
  const int32_t now = calendar ? int32_t(REX_LOAD_U32(calendar + kToday)) : 0;
  if (calendar && info && (now == -1 || (g_guessed_today && uint32_t(now) == g_guessed_today))) {
    g_guessed_today = 0;
    const int32_t year = int32_t(REX_LOAD_U32(info + 84)), month = int32_t(REX_LOAD_U32(info + 80)),
                  day = int32_t(REX_LOAD_U32(info + 76));
    if (year > 1900 && month >= 0 && month < 12 && day >= 0 && day < 31) {
      const int32_t today = DayNumber(year, month, day);
      REX_STORE_U32(calendar + kToday, uint32_t(today));
      REXLOG_INFO("[gmc] advance: the new league's date set to {} ({}-{}-{})", today, year, month + 1, day + 1);
    }
  }
  GmcTraceAdvance(base, info, false);
  gmc32_sub_831746E0(ctx, base);
  GmcTraceAdvance(base, info, true);
}

// The game simulation's weighted pick, sub_82A57778(r3 = weights, r4 = count, r5 = their total)
// -> an index: a random draw below the total, then the weights in turn. Its callers trust it, and
// an advance (the commissioner's game simulating the league's games) died on what it does with
// odd candidates: a total of 0 divides by zero (sub_82A57670 traps), an index of `count` (the
// draw past the weights) reads a player past the ones on the ice, and the puck carrier pick
// (sub_82989A78) draws again for as long as it gets the carrier back, which never ends when he
// is the only one with a weight. So: no draw on a total of 0, the index kept below `count`, and
// after 32 identical draws in a row the next candidate instead.
REX_EXTERN(__imp__sub_82A57778);
extern "C" REX_FUNC(sub_82A57778) {
  static thread_local uint32_t last_weights = 0, last_result = 0, repeats = 0;
  const uint32_t weights = ctx.r3.u32;
  const int32_t count = int32_t(ctx.r4.u32), total = int32_t(ctx.r5.u32);
  if (count <= 0) {
    ctx.r3.u64 = 0;
    return;
  }
  if (total <= 0) {
    ctx.r3.u64 = 0;
  } else {
    __imp__sub_82A57778(ctx, base);
    if (int32_t(ctx.r3.u32) >= count || int32_t(ctx.r3.u32) < 0) ctx.r3.u64 = uint64_t(count - 1);
  }
  if (weights == last_weights && ctx.r3.u32 == last_result) {
    if (++repeats >= 32) {
      repeats = 0;
      ctx.r3.u64 = uint64_t((last_result + 1) % uint32_t(count));
    }
  } else {
    repeats = 0;
  }
  last_weights = weights;
  last_result = ctx.r3.u32;
}

// The simulation's position draw, sub_82A5C4D0(r3 = the draw table, r4, r5) -> a position (0 C,
// 1 LW, 2 RW, 3 LD, 4 RD), which sub_8298A438 then looks for among a side's players on the
// ice, drawing again until it finds one. A side killing a penalty with four (C, LW, LD, RD)
// has no right wing, and in a league advance the draw kept asking for one: the advance never
// ended. After 32 draws in a row from the same caller, the next ones walk the positions in turn,
// which reaches one that is on the ice. (The count starts again with every sub_8298A438.)
void GmcTracePositions(uint8_t* base, uint32_t sim);  // gmc_trace.cpp
static thread_local uint32_t g_position_draws = 0;
static thread_local int g_in_position_search = 0;
REX_EXTERN(__imp__sub_8298A438);
extern "C" REX_FUNC(sub_8298A438) {
  const uint32_t sim = ctx.r3.u32;
  GmcTracePositions(base, sim);
  // A side with nobody counted on the ice (it happened in simulated overtime) has no one to
  // find: the event is left out.
  for (uint32_t side = 0; side < 2; ++side) {
    if (int32_t(REX_LOAD_U32(sim + (4509 + side) * 4)) <= 0 || int32_t(REX_LOAD_U32(sim + 18036 + side * 4)) <= 0) {
      static int logged = 0;
      if (logged++ < 20) REXLOG_WARN("[gmc] simulation: side {} has nobody on the ice; event skipped", side);
      return;
    }
  }
  g_position_draws = 0;
  ++g_in_position_search;
  __imp__sub_8298A438(ctx, base);
  --g_in_position_search;
}
REX_EXTERN(__imp__sub_82A5C4D0);
extern "C" REX_FUNC(sub_82A5C4D0) {
  if (g_in_position_search && ++g_position_draws > 32) {
    ctx.r3.u64 = uint64_t(g_position_draws % 5);
    return;
  }
  __imp__sub_82A5C4D0(ctx, base);
}

// The end of an advance: it has played the period's games, which moved the league's date (the
// calendar's +16) on past the period, and it compares that date with "the period's start" from
// the league's info (sub_82E27EC0(out, year, month, day) called at 0x83175870 makes its day
// number). A GM Connected league's date and period are the server's (online/matchserver/
// gmconnected.py moves them at tickprocessing start and end), so that comparison could never
// hold and every advance restored the league. The comparison is made to hold: the start it
// reads is the league's date.
REX_EXTERN(__imp__sub_82E27EC0);
extern "C" REX_FUNC(sub_82E27EC0) {
  const uint32_t out = ctx.r3.u32, lr = uint32_t(ctx.lr);
  __imp__sub_82E27EC0(ctx, base);
  if (lr != 0x83175874) return;
  const uint32_t calendar = REX_LOAD_U32(kCalendar);
  if (!calendar) return;
  const uint32_t today = REX_LOAD_U32(calendar + kToday);
  REXLOG_INFO("[gmc] advance: played up to day {} (the period began {})", int32_t(today), int32_t(REX_LOAD_U32(out)));
  REX_STORE_U32(out, today);
}

// A player's overall: sub_82B1FAC8(r3 = player record, r4 = mode) works it out from the record's
// first rating set (+130: overall and 32 ratings) and the rating weights of the player's position
// and style (sub_82A66610 sums the table at +212 of *0x83BD8464, sub_82A66948 makes it 0..63, value
// - 36). Each player of a GM Connected league reply (sub_831D0FF8) gets his overall (p_overall /
// g_overall, +130) replaced with that. The league service fills that set (delta_p_* / delta_g_*,
// online/matchserver/gmconnected.py served_player); a player who still came out 0 (36 on screen)
// keeps the overall the service sent, still at +130 then. Offline records hold 0 there.
REX_EXTERN(__imp__sub_82B1FAC8);
extern "C" REX_FUNC(sub_82B1FAC8) {
  const uint32_t record = ctx.r3.u32;
  __imp__sub_82B1FAC8(ctx, base);
  if (ctx.r3.u32 != 0 || !record) return;
  const uint8_t sent = REX_LOAD_U8(record + 130);
  if (sent == 0 || sent > 63) return;
  static int logged = 0;
  if (logged++ < 3) REXLOG_INFO("[gmc] overall: computed 0, keeping the league's {}", sent);
  ctx.r3.u64 = sent;
}

// A player's age is the league's date (the calendar's +16) less his birthday. A league just made
// has no date until its first advance (it stays -1, see sub_831746E0), so every age the hub
// showed in the meantime was in the millions. sub_831D0FF8 (r3 = the player a league reply
// read) runs as each player arrives: a league without a date gets the day a new league begins
// then, which its first advance puts right.
REX_EXTERN(__imp__sub_831D0FF8);
extern "C" REX_FUNC(sub_831D0FF8) {
  if (const uint32_t calendar = REX_LOAD_U32(kCalendar);
      calendar && int32_t(REX_LOAD_U32(calendar + kToday)) == -1) {
    REX_STORE_U32(calendar + kToday, kLeagueStart);
    g_guessed_today = kLeagueStart;
    REXLOG_INFO("[gmc] the new league has no date yet: day {} until its first advance", kLeagueStart);
  }
  __imp__sub_831D0FF8(ctx, base);
}

// sub_8316D6B8(r3 = error 1..11) shows a league service error ("This RinkSide server is
// currently not available": the game words them all alike; tools/content/roster_default.py adds the
// cause). Logged with its caller, so a player's log says which request failed and why.
REX_EXTERN(__imp__sub_8316D6B8);
extern "C" REX_FUNC(sub_8316D6B8) {
  REXLOG_WARN("[gmc] league service error {} shown (caller {:08X})", int32_t(ctx.r3.u32), uint32_t(ctx.lr));
  __imp__sub_8316D6B8(ctx, base);
}

// The league service request itself: sub_83193BA0 sends one and waits for it (r3 -> 0 when a
// reply came, else the transport failed: no connection, the 15 s timeout, an HTTP error). Its
// caller (sub_82B08600) tries three times, then shows error 2. A failure, or a slow reply, is
// logged with how long it took, so a player's log says which way it went.
REX_EXTERN(__imp__sub_83193BA0);
extern "C" REX_FUNC(sub_83193BA0) {
  const auto started = std::chrono::steady_clock::now();
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_83193BA0(ctx, base);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
  if (ctx.r3.u32 != 0 || ms >= 3000)
    REXLOG_WARN("[gmc] league request -> {} after {} ms (caller {:08X})", int32_t(ctx.r3.u32), ms, lr);
}

// The two reply handlers' failure callbacks that say "not available (error: connection)" on
// their own (vtable slots at 0x8217593C and 0x8217ACE4, not through sub_8316D6B8).
void GmcLogFailureCallback(uint8_t* base, const char* name, uint32_t self, uint32_t lr);
#define GMC_FAILURE_CALLBACK(fn)                                   \
  REX_EXTERN(__imp__##fn);                                         \
  extern "C" REX_FUNC(fn) {                                        \
    GmcLogFailureCallback(base, #fn, ctx.r3.u32, uint32_t(ctx.lr));\
    __imp__##fn(ctx, base);                                        \
  }
GMC_FAILURE_CALLBACK(sub_831A9920)
GMC_FAILURE_CALLBACK(sub_831F6388)

// The draft's order (sub_82B741E8 makes a new draft, then sub_82A2ED68(r4 year, r5 round 1's order,
// r6 the later rounds', r7 the number of teams) posts it): it indexes a table per team by each
// place's team, so a place left unfilled (an order of fewer teams than the count: teams that
// missed the playoffs and playoff teams not adding up to it) wrote past the table and crashed the
// game. Each order is logged; a place holding no team, or a team twice, gets the teams missing from
// it, in team order.
REX_EXTERN(__imp__sub_82A2ED68);
namespace {
void FillOrder(uint8_t* base, uint32_t order, uint32_t teams, const char* which) {
  if (!order || teams == 0 || teams > 64) return;
  bool seen[64] = {};
  std::string list;
  int bad = 0;
  for (uint32_t i = 0; i < teams; ++i) {
    const int32_t t = int32_t(REX_LOAD_U32(order + 4 * i));
    list += fmt::format(" {}", t);
    if (t < 0 || uint32_t(t) >= teams || seen[t]) {
      ++bad;
      REX_STORE_U32(order + 4 * i, 0xFFFFFFFFu);
    } else {
      seen[t] = true;
    }
  }
  REXLOG_INFO("[gmc] draft order ({}, {} teams):{}", which, teams, list);
  if (!bad) return;
  uint32_t next = 0;
  for (uint32_t i = 0; i < teams; ++i) {
    if (REX_LOAD_U32(order + 4 * i) != 0xFFFFFFFFu) continue;
    while (next < teams && seen[next]) ++next;
    if (next >= teams) break;
    REX_STORE_U32(order + 4 * i, next);
    seen[next] = true;
  }
  REXLOG_WARN("[gmc] draft order ({}): {} places without a team filled with the teams missing from it", which, bad);
}
}  // namespace
extern "C" REX_FUNC(sub_82A2ED68) {
  FillOrder(base, ctx.r5.u32, ctx.r7.u32, "round 1");
  FillOrder(base, ctx.r6.u32, ctx.r7.u32, "later rounds");
  __imp__sub_82A2ED68(ctx, base);
}

// A team's draft picks (sub_82A2DB40(r3 = list, r4 = team) -> their count): it fills the list (+8 count,
// +12 an array of 16 bytes a pick: u16 year at +0, round +2, overall pick +3, from team +4, owner +5,
// player +8) in the league table's order, and the table keeps a year's picks at (year mod 6) x 224. So the
// trade screens listed 2020's and 2021's picks before 2016's. In GM Connected they are listed by year,
// round and pick (every caller takes the entries one by one, so only their order changes).
REX_EXTERN(__imp__sub_82A2DB40);
extern "C" REX_FUNC(sub_82A2DB40) {
  const uint32_t list = ctx.r3.u32;
  __imp__sub_82A2DB40(ctx, base);
  if (!nhl_gmc32 || !list) return;
  const uint32_t count = REX_LOAD_U32(list + 8), array = REX_LOAD_U32(list + 12);
  if (count < 2 || count > 2048 || !array) return;
  struct Pick {
    uint8_t bytes[16];
    uint32_t order() const { return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) | (bytes[2] << 8) | bytes[3]; }
  };
  std::vector<Pick> picks(count);
  for (uint32_t i = 0; i < count; ++i)
    for (uint32_t b = 0; b < 16; ++b) picks[i].bytes[b] = REX_LOAD_U8(array + i * 16 + b);
  std::stable_sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) { return a.order() < b.order(); });
  for (uint32_t i = 0; i < count; ++i)
    for (uint32_t b = 0; b < 16; ++b) REX_STORE_U8(array + i * 16 + b, picks[i].bytes[b]);
}

// The league's event log (*0x83BDCAB0, made by sub_82BBAF58) calls every listener's method 1 for each record
// it commits (sub_82BB7480): entries of 8 bytes from +16 of the log, {object, priority}, their number a
// global (0x83BDCAB4). Six listeners register when a league loads (sub_82BB5DD8) and none is removed. In a
// commissioner's game that had run since before the Entry Draft, the entries were found empty while the count
// still said 6 (what empties them is not known: not the log's own clear or set-up, not a memset, and not on
// every run), so the CPU GMs' signing of drafted prospects (sub_82B9B108) called methods of null objects:
// #182, "Call to invalid or unregistered function at guest address 0x00001101" in the first free agency
// advance after the draft. So a commit notifies only the log's leading callable listeners: the count is
// lowered for that call and put back.
namespace {
constexpr uint32_t kEventListenerCount = 0x83BDCAB4;
constexpr uint32_t kEventListeners = 16;  // in a log: {object, priority} x the count

bool Callable(uint8_t* base, rex::runtime::FunctionDispatcher* dispatcher, uint32_t object) {
  if (object < 0x40000000 || object >= 0xC0000000) return false;
  const uint32_t vtable = REX_LOAD_U32(object);
  if (vtable < 0x82000000 || vtable >= 0x84000000) return false;
  const uint32_t method = REX_LOAD_U32(vtable + 4);
  return method && dispatcher->GetFunction(method);
}
}  // namespace

REX_EXTERN(__imp__sub_82BB7480);
extern "C" REX_FUNC(sub_82BB7480) {
  const uint32_t log = ctx.r3.u32;
  auto* dispatcher = rex::Runtime::instance() ? rex::Runtime::instance()->function_dispatcher() : nullptr;
  const int32_t count = int32_t(REX_LOAD_U32(kEventListenerCount));
  int32_t callable = 0;
  if (log && dispatcher)
    while (callable < count && Callable(base, dispatcher, REX_LOAD_U32(log + kEventListeners + 8 * uint32_t(callable))))
      ++callable;
  if (!log || !dispatcher || callable == count) {
    __imp__sub_82BB7480(ctx, base);
    return;
  }
  static std::atomic<int> reported{0};
  if (reported.fetch_add(1) < 5) {
    std::string bytes;  // the log's head and first listener entries: what wrote over them
    for (uint32_t a = log; a < log + 0x50; a += 4) bytes += fmt::format(" {:08X}", REX_LOAD_U32(a));
    REXLOG_WARN("[gmc] event log {:08X}: {} of its {} listeners callable (main log {:08X}); the rest left out;{}", log,
                callable, count, REX_LOAD_U32(kEventListenerCount - 4), bytes);
  }
  REX_STORE_U32(kEventListenerCount, uint32_t(callable));
  __imp__sub_82BB7480(ctx, base);
  // put the main log's count back (with any listener added meanwhile)
  REX_STORE_U32(kEventListenerCount, uint32_t(count + int32_t(REX_LOAD_U32(kEventListenerCount)) - callable));
}

// Rig only (scripts/e2e/bagm_rights_check.ps1 -Env): NHL_TEST_NEW_DRAFT=1 runs the season calendar's "new draft" event (sub_82B4BBC0 at 0x82B4BDFC:
// sub_82B77480 then sub_82B741E8) before the first calendar event of a 32-team league's advance, so the
// Entry Draft's set-up can be watched (NHL_WATCH on the league event log) without playing a season;
// NHL_TEST_CPU_DRAFT=1 then runs the CPU draft (sub_82B6F488: the board set-up and the 7 x 32 picks).
REX_EXTERN(__imp__sub_82B4BBC0);
extern "C" REX_FUNC(sub_82B4BBC0) {
  static const bool test = [] { const char* v = std::getenv("NHL_TEST_NEW_DRAFT"); return v && *v == '1'; }();
  static std::atomic<bool> done{false};
  if (test && nhl_gmc32 && !done.exchange(true)) {
    PPCContext c = ctx;
    c.r1.u64 = uint32_t(ctx.r1.u32 - 512);
    REXLOG_WARN("[gmc] test: the new draft event, before the event {}", ctx.r4.s32);
    sub_82B77480(c, base);
    const uint32_t draft = c.r3.u32;
    sub_82B741E8(c, base);
    REXLOG_WARN("[gmc] test: the new draft event done (event log {:08X}, draft {:08X}, teams {})", REX_LOAD_U32(0x83BDCAB0),
                draft, REX_LOAD_U32(draft + 336));
    if (std::getenv("NHL_TEST_CPU_DRAFT")) {  // then the draft day's CPU draft (sub_82B4BBC0's draft event)
      c.r3.u64 = draft;
      sub_82B6F488(c, base);
      REXLOG_WARN("[gmc] test: the CPU draft done (teams {}, picks {}, +376 {:08X})", REX_LOAD_U32(draft + 336),
                  REX_LOAD_U32(draft + 312), REX_LOAD_U32(draft + 376));
    }
  }
  __imp__sub_82B4BBC0(ctx, base);
}
