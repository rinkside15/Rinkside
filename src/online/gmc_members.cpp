// GM Connected > League Members: the popup for a member (documentation/online/gm-connected.md).
//
// sub_831A9BB8(r3 = the screen) picks it: the list's entries are 72 bytes at *(screen+3772), the cursor at
// +140; it reads the viewer's own member records (64 bytes each) with sub_8312F298 (called from 0x831A9BE0)
// and takes the member as the viewer when record+40 equals entry+16. Both are a word EA's service filled and
// RinkSide's leaves at -1, so every member was the viewer, and a commissioner only ever got "Leave League" /
// "No actions available" instead of Assign Commissioner, Assign GM and Kick. The member is told apart by
// persona instead: the record holds it at +8 (high, low), the entry its low word at +20.

#include <cstdint>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {
constexpr uint32_t kChooserCall = 0x831A9BE4;  // sub_8312F298's return address in sub_831A9BB8
uint32_t g_entry = 0;                           // the member under the cursor, while sub_831A9BB8 runs
}  // namespace

REX_EXTERN(__imp__sub_8312F298);
extern "C" REX_FUNC(sub_8312F298) {
  const uint32_t out = ctx.r5.u32, lr = uint32_t(ctx.lr);
  __imp__sub_8312F298(ctx, base);
  if (lr != kChooserCall || !g_entry || !out || !(ctx.r3.u32 & 0xFF)) return;
  const uint32_t rec = REX_LOAD_U32(out);
  if (!rec || rec >= REX_LOAD_U32(out + 4)) return;
  const uint32_t id = REX_LOAD_U32(g_entry + 16);
  const bool me = REX_LOAD_U32(rec + 12) == REX_LOAD_U32(g_entry + 20);
  REX_STORE_U32(rec + 40, me ? id : ~id);
}

REX_EXTERN(__imp__sub_831A9BB8);
extern "C" REX_FUNC(sub_831A9BB8) {
  const uint32_t screen = ctx.r3.u32;
  g_entry = screen ? REX_LOAD_U32(screen + 3772) + REX_LOAD_U32(screen + 140) * 72 : 0;
  __imp__sub_831A9BB8(ctx, base);
  g_entry = 0;
  if (screen) REXLOG_INFO("[gmc] league members: popup {}", REX_LOAD_U32(screen + 160));
}
