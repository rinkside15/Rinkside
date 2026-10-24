// Guest frame-rate cap override (NHL_PRESENT_INTERVAL=<0..3>).
//
// The game caps itself through the 360 D3D presentation interval, not a timer
// of its own: D3D Swap (sub_827F0F38) packs the device's PRESENTINTERVAL render
// state (device+14000) into bits 8-11 of a swap descriptor and queues
// sub_827F0D88 to run when the GPU reaches the swap. That function computes the
// vblank the flip may happen on (last flip vblank + interval) and queues the
// flip; the vblank interrupt (sub_827F0C58) performs it and wakes the waiting
// Present. NHL Legacy uses interval 2: one frame per two 60 Hz vblanks = 30 fps.
//
// Rewriting the interval bits here changes the cap without touching the guest
// render state: 1 = a frame per vblank (60 fps at the 60 Hz guest vblank),
// 0 = flip on the next vblank as soon as the frame is ready. Flips still happen
// only on guest vblanks, so the guest vblank rate bounds the frame rate.
//
// Unset = pass-through.

#include <cstdint>
#include <cstdlib>

#include "generated/default/nhllegacy_init.h"

#include <rex/hook.h>
#include <rex/logging.h>

namespace {

constexpr uint32_t kIntervalShift = 8;
constexpr uint32_t kIntervalMask = 0xFu << kIntervalShift;

// -1 = leave the guest's interval alone.
const int32_t g_interval = [] {
  const char* v = std::getenv("NHL_PRESENT_INTERVAL");
  if (!v || !*v) return -1;
  long n = std::strtol(v, nullptr, 10);
  return n < 0 ? -1 : int32_t(n > 3 ? 3 : n);
}();

}  // namespace

// Swap queue (r3 = swap descriptor; interval in bits 8-11).
REX_HOOK_RAW(sub_827F0D88) {
  if (g_interval >= 0) {
    const uint32_t desc = ctx.r3.u32;
    // Log each change of the guest's own interval (boot, menus and gameplay
    // can differ).
    static uint32_t last_guest = ~0u;
    const uint32_t guest = (desc & kIntervalMask) >> kIntervalShift;
    if (guest != last_guest) {
      last_guest = guest;
      REXLOG_INFO("[frame-pacing] present interval {} -> {}", guest, g_interval);
    }
    ctx.r3.u64 = (desc & ~kIntervalMask) | (uint32_t(g_interval) << kIntervalShift);
  }
  __imp__sub_827F0D88(ctx, base);
}
