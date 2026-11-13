// A player who leaves a Team Play session and joins it again before the match crashed as the match
// started loading: "Call to invalid or unregistered function at guest address 0x00000000" in
// sub_82E78C30, reached from the lobby's lineup pass (sub_83215978, the positions of the session's
// users). sub_82E78C30(item) asks item+36's object (method +92 of its interface at +8) and answers
// 0 when item+36 is null; on the rejoined copy one item still points at an object whose interface
// has no method there (its own entry from before it left, freed). Prod 2026-11-13 game 3239: that
// copy hung on the loading screen until the relay kicked it, and the others waited 112 s for it.
// Rig: 3 copies, 3 on 3, Player3 leaves and joins again, Ready -> the same crash on Player3.
//
// A dead object answers as a missing one (0), as the function does for item+36 == null.

#include <atomic>
#include <cstdint>

#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"

namespace {
// The image's code (functions are registered from 0x82000000 to the end of .text).
bool IsCode(uint32_t a) { return a >= 0x82000000u && a < 0x84000000u && (a & 3) == 0; }
}  // namespace

REX_EXTERN(__imp__sub_82E78C30);
extern "C" REX_FUNC(sub_82E78C30) {
  const uint32_t item = ctx.r3.u32;
  const uint32_t obj = item ? REX_LOAD_U32(item + 36) : 0;
  if (obj) {
    const uint32_t vtable = REX_LOAD_U32(obj + 8);
    const uint32_t method = vtable >= 0x82000000u && vtable < 0x84000000u ? REX_LOAD_U32(vtable + 92) : 0;
    if (!IsCode(method)) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 8)
        REXLOG_WARN("[rejoin-guard] sub_82E78C30: item {:08X} -> object {:08X} has no interface ({:08X}, method {:08X}): "
                    "answered as none",
                    item, obj, vtable, method);
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82E78C30(ctx, base);
}
