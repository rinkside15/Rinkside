// The fantasy draft's object and its 32-team tables (tools/codegen/gmc32_sites.py stage FD,
// documentation/investigations/2026-12-04/index.md). The object (*0x83BDC6A0, made by sub_829CCE78 through
// sub_82B80C10) used to hold its per-team tables at +324..+14848, sized for 30 teams; stage FD moves them to the
// object's new end with room for 32. Each draft logs its team count once.
//
// NHL_TEST_FANTASY_CANARY=1 (rig): once the object is made, the tables' old room (+324..+564 and +568..+14848)
// is filled with 0xFE bytes; when the object is destroyed (sub_82B80BC0) the room is checked. A change there
// means an instruction still writes a table at its old place (a missed site); a read of one would see 0xFEFEFEFE
// (a team index far out of range) and go wrong at once.

#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {
constexpr uint32_t kOldFirst = 324, kMask = 564, kOldEnd = 14848;

bool CanaryOn() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_TEST_FANTASY_CANARY");
    return v && *v == '1';
  }();
  return on;
}
}  // namespace

REX_EXTERN(__imp__sub_829CCE78);
extern "C" REX_FUNC(sub_829CCE78) {
  const uint32_t session = ctx.r3.u32;
  __imp__sub_829CCE78(ctx, base);
  const uint32_t draft = REX_LOAD_U32(session + 9252);
  if (!draft) return;
  REXLOG_INFO("[fantasy-draft] object {:08X}: {} teams", draft, REX_LOAD_U32(draft + 48));
  if (!CanaryOn()) return;
  for (uint32_t off = kOldFirst; off < kOldEnd; ++off)
    if (off < kMask || off >= kMask + 4) REX_STORE_U8(draft + off, 0xFE);
  REXLOG_INFO("[fantasy-draft] test: old table room of {:08X} filled", draft);
}

REX_EXTERN(__imp__sub_82B80BC0);
extern "C" REX_FUNC(sub_82B80BC0) {
  const uint32_t draft = ctx.r3.u32;
  if (CanaryOn() && draft) {
    uint32_t changed = 0, first = 0;
    for (uint32_t off = kOldFirst; off < kOldEnd; ++off) {
      if (off >= kMask && off < kMask + 4) continue;
      if (REX_LOAD_U8(draft + off) != 0xFE && changed++ == 0) first = off;
    }
    if (changed)
      REXLOG_WARN("[fantasy-draft] test: old table room of {:08X} changed: {} bytes, first at +{}", draft, changed,
                  first);
    else
      REXLOG_INFO("[fantasy-draft] test: old table room of {:08X} intact", draft);
  }
  __imp__sub_82B80BC0(ctx, base);
}

// The league set-up after a draft (sub_82B3A230) copies each team's drafted skaters (+0 count, room for 45) and
// goalies (+4 count, room for 12) out of its team block. A team over either room wrote over the next block: with
// the 32-team tables' position quotas misread, a team drafted 32 goalies and the set-up crashed on the next
// team's garbage counts. The rig (NHL_TEST_FANTASY_CANARY=1) checks this line.
REX_EXTERN(__imp__sub_82B3A230);
extern "C" REX_FUNC(sub_82B3A230) {
  const uint32_t draft = REX_LOAD_U32(0x83BDC6A0);
  if (CanaryOn() && draft) {
    constexpr uint32_t kBlocks = 16160, kBlock = 236;  // tools/codegen/gmc32_sites.py FD_DB
    const uint32_t n = REX_LOAD_U32(draft + 48);
    uint32_t skaters = 0, goalies = 0, total = 0;
    for (uint32_t k = 0; k < n && k < 32; ++k) {
      const uint32_t s = REX_LOAD_U32(draft + kBlocks + kBlock * k), g = REX_LOAD_U32(draft + kBlocks + kBlock * k + 4);
      skaters = s > skaters ? s : skaters;
      goalies = g > goalies ? g : goalies;
      total += g;
    }
    REXLOG_INFO("[fantasy-draft] test: {} teams' blocks: most skaters {}, most goalies {}, goalies in all {}", n, skaters,
                goalies, total);
  }
  __imp__sub_82B3A230(ctx, base);
}
