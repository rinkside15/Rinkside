// Crash guards inside game functions (2026-12-04 crash report triage,
// documentation/investigations/2026-12-04/index.md). tools/codegen/guard_patch_gen.py copies each function listed in
// tools/codegen/guard_patch_sites.py with one checked instruction as guarded_sub_X (src/guard_patched.gen.cpp); the
// hooks here run that copy in place of the game's. Each check fires only on a state the original crashes on
// (a null object it calls through, a table index past its end), so healthy runs take the same path on every
// copy; the checks are loads and compares, no guest calls.
//
// NHL_GUARD_PATCHES=0 runs the originals. NHL_TEST_GUARD_SITE=<site>[:<n>] (rig): the n-th pass (default 1)
// through that site takes the guard's path as if the object were missing. Sites: 1 league draft team source
// (sub_82AC16E8), 2 camera replay collection (sub_834665C0), 3 player type name (sub_82A8F938), 4 lobby
// notification (sub_82E98720).

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {
const char* SiteName(int site) {
  switch (site) {
    case 1: return "league draft: no team source, its update skipped";
    case 2: return "camera refresh: no replay collection, no selected entry";
    case 3: return "player type past its name table, shown as type 0";
    case 4: return "lobby notification: no object, notification ended";
    case 5: return "series query: no series";
    default: return "?";
  }
}

struct Test {
  int site = 0, n = 1;
};
const Test& TestSpec() {
  static const Test t = [] {
    Test r;
    if (const char* v = std::getenv("NHL_TEST_GUARD_SITE"); v && *v) {
      r.site = std::atoi(v);
      if (const char* c = std::strchr(v, ':')) r.n = std::max(1, std::atoi(c + 1));
    }
    return r;
  }();
  return t;
}
}  // namespace

bool GuardPatchesOn() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_GUARD_PATCHES");
    return !(v && *v == '0');
  }();
  return on;
}

extern "C" bool nhl_guard_test(int site) {
  const Test& t = TestSpec();
  if (t.site != site) return false;
  static std::atomic<int> passes{0};
  return passes.fetch_add(1) + 1 == t.n;
}

extern "C" bool nhl_guard_hit(int site, uint32_t value, uint32_t at) {
  static std::atomic<int> logged[8];
  const int i = site >= 0 && site < 8 ? site : 0;
  if (logged[i].fetch_add(1) < 8)
    REXLOG_WARN("[null-guard] site {} at {:08X}: {} (value {:08X}{})", site, at, SiteName(site), value,
                TestSpec().site == site ? ", test armed" : "");
  return true;
}

#define GUARD_PATCH(addr)                                \
  REX_EXTERN(__imp__sub_##addr);                         \
  REX_EXTERN(guarded_sub_##addr);                        \
  extern "C" REX_FUNC(sub_##addr) {                      \
    if (GuardPatchesOn()) return guarded_sub_##addr(ctx, base); \
    __imp__sub_##addr(ctx, base);                        \
  }

GUARD_PATCH(82AC16E8)
GUARD_PATCH(82A8F938)
GUARD_PATCH(82E98720)
// sub_834665C0 is owned by src/camera_director_lock.cpp; its body runs through ObserverCameraRefresh
// (src/online/observer_camera.cpp), which calls CameraRefreshBody below.
REX_EXTERN(__imp__sub_834665C0);
REX_EXTERN(guarded_sub_834665C0);
void CameraRefreshBody(PPCContext& ctx, uint8_t* base) {
  if (GuardPatchesOn()) return guarded_sub_834665C0(ctx, base);
  __imp__sub_834665C0(ctx, base);
}

// --- A series query with no series (0.32.1: Stretchy1212, offline series with a roster save) ---
// sub_82AB4950 (an ActionScript native): the series u32[0x83BD9784] (made by sub_82A731E0, cleared by its
// teardown sub_82A732F8) is asked its +280 (refresh flags) then +284 (all 60 bytes at +2232 set?) with no check;
// with none it called address 0 (abort, guest lr 82AB4990). No series now answers false (r3 = 0), with no
// guest call. NHL_TEST_GUARD_SITE=5 empties it for the first ask.
REX_EXTERN(__imp__sub_82AB4950);
extern "C" REX_FUNC(sub_82AB4950) {
  const uint32_t series = REX_LOAD_U32(0x83BD9784);
  const bool test = nhl_guard_test(5);
  if (GuardPatchesOn() && (test || !series || !REX_LOAD_U32(series) || !REX_LOAD_U32(REX_LOAD_U32(series) + 280) ||
                           !REX_LOAD_U32(REX_LOAD_U32(series) + 284))) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] series query with no series {:08X} (from {:08X}{}): answered false", series,
                  uint32_t(ctx.lr), test ? ", test" : "");
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82AB4950(ctx, base);
}
