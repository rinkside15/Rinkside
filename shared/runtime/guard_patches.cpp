// Crash guards inside game functions (2026-12-04 crash report triage,
// documentation/investigations/2026-12-04/index.md). tools/codegen/guard_patch_gen.py copies each function listed in
// tools/codegen/guard_patch_sites.py with one checked instruction as guarded_sub_X (shared/runtime/guard_patched.gen.cpp); the
// hooks here run that copy in place of the game's. Each check fires only on a state the original crashes on
// (a null object it calls through, a table index past its end), so healthy runs take the same path on every
// copy; the checks are loads and compares, no guest calls.
//
// NHL_GUARD_PATCHES=0 runs the originals. NHL_TEST_GUARD_SITE=<site>[:<n>] (rig): the n-th pass (default 1)
// through that site takes the guard's path as if the object were missing. Sites: 1 league draft team source
// (sub_82AC16E8), 2 camera replay collection (sub_834665C0), 3 player type name (sub_82A8F938), 4 lobby
// notification (sub_82E98720), 6 league draft team count (sub_82BD23F0), 7
// Versus team select service (sub_82A2F470), 8 allocation walk (sub_827136F8).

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
    case 6: return "league draft: no team source, count 2";
    case 8: return "allocation walk: corrupt allocator skipped";
    case 7: return "Versus team select: front-end service with no +32 (live one used, or answered false)";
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

extern "C" bool nhl_guard_alloc_ok(uint8_t* base, uint32_t allocator, uint32_t fn) {
  if (allocator < 0x40000000u || (allocator & 3)) return false;
  const uint32_t vt = REX_LOAD_U32(allocator);
  if (vt < 0x82000000u || vt >= 0x82400000u || (vt & 3)) return false;
  return fn - uint32_t(REX_CODE_BASE) < uint32_t(REX_CODE_SIZE) && !(fn & 3);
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
GUARD_PATCH(82BD23F0)
GUARD_PATCH(82A2F470)
GUARD_PATCH(827136F8)
// sub_834665C0 is owned by shared/gameplay/camera_director_lock.cpp; its body runs through ObserverCameraRefresh
// (online/client/spectating/observer_camera.cpp), which calls CameraRefreshBody below.
REX_EXTERN(__imp__sub_834665C0);
REX_EXTERN(guarded_sub_834665C0);
void CameraRefreshBody(PPCContext& ctx, uint8_t* base) {
  if (GuardPatchesOn()) return guarded_sub_834665C0(ctx, base);
  __imp__sub_834665C0(ctx, base);
}

// --- A series query with no series (0.32.1 and 0.32.8: Stretchy1212, offline series, 32-team roster) ---
// sub_82AB4950 (an ActionScript native): the series u32[0x83BD9784] (made by sub_82A731E0, cleared by its
// teardown sub_82A732F8) is asked its +280 (refresh flags) then +284 (all 60 bytes at +2232 set?) with no check;
// with none it called address 0 (abort, guest lr 82AB4990). The first guard checked the series once on entry
// and then ran the original: 0.32.8 still called 0 at lr 82AB4990, the +284 call, with no guard line logged. The
// original reads the series' vtable again after +280, and that call can leave the object without one (a series
// being torn down: the base vtable's +284 is 0). So the function is done here instruction for instruction (one
// guest context, its 96-byte frame, r31 the series) with a check before each call: no series, no vtable or no
// method answers false (r3 = 0), as the original's caller reads "not set". A healthy series takes the original's
// two calls, so copies in a match take the same path. NHL_TEST_GUARD_SITE=5[:n]: the n-th ask sees no +284.
extern "C" REX_FUNC(sub_82AB4950) {
  if (!GuardPatchesOn()) {
    __imp__sub_82AB4950(ctx, base);
    return;
  }
  auto method = [&](uint32_t object, uint32_t slot) -> uint32_t {
    if (!object) return 0;
    const uint32_t vtable = REX_LOAD_U32(object);
    return vtable ? REX_LOAD_U32(vtable + slot) : 0;
  };
  auto missing = [&](uint32_t series, const char* what) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] series query (from {:08X}): series {:08X} has no {}; answered false", uint32_t(ctx.lr),
                  series, what);
    ctx.r3.u64 = 0;
  };
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 96);
  const uint32_t series = REX_LOAD_U32(0x83BD9784);
  c.r31.u64 = series;
  const uint32_t refresh = method(series, 280);
  if (!refresh) return missing(series, series ? "+280" : "object");
  c.r3.u64 = series;
  {
    PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(refresh);
  }
  const uint32_t all_set = nhl_guard_test(5) ? 0 : method(series, 284);  // the vtable read again, as the original
  if (!all_set) return missing(series, "+284 after its refresh");
  c.r3.u64 = series;
  {
    PPCContext& ctx = c;
    REX_CALL_INDIRECT_FUNC(all_set);
  }
  ctx.r3.u64 = c.r3.u64;
}
