// Guest frame-rate cap (fps_cap setting / NHL_FPS_CAP=<fps|-1>).
//
// The game caps itself through the 360 D3D presentation interval, not a timer
// of its own: D3D Swap (sub_827F0F38) packs the device's PRESENTINTERVAL render
// state (device+14000) into bits 8-11 of a swap descriptor and queues
// sub_827F0D88 to run when the GPU reaches the swap. That function computes the
// vblank the flip may happen on (last flip vblank + interval) and queues the
// flip; the vblank interrupt (sub_827F0C58) performs it and wakes the waiting
// Present. NHL Legacy uses interval 2 in menus (30 fps at the 60 Hz guest
// vblank) and 1 in gameplay.
//
// A cap is applied by running the guest vblank at a multiple of it (the SDK
// guest_vblank_rate cvar) and rewriting the interval bits to that multiple.
// The multiple (2) keeps the cap but halves the step a late frame falls back
// by: with a 120 fps cap a 10 ms frame waits for the third 240 Hz vblank
// (80 fps) instead of the second 120 Hz one (60 fps). Uncapped = interval 1 at
// a 1000 Hz vblank.
//
// Simulation speed does not follow the frame rate: the game times play from
// the guest clock. Checked with CPU-vs-CPU Play Now games: the game clock ran
// 6.0 game-s per real second at the stock cap and with a 120 fps cap while the
// frame rate moved between 65 and 99 fps.
//
// Its interval-2 scenes do follow it: the scripted NIS cameras (the shootout's
// nis\NHL08_Shootout_*.cba, between attempts) step once per frame at 30 fps.
// Uncapped they ran several times too fast and swung off the play into the
// crowd. So while the game asks for interval 2+, Swap waits until that many
// 60 Hz vblanks have passed since the last one, as the console's Present does;
// gameplay (interval 1) keeps the cap. NHL_PACE_GUEST_INTERVAL=0 disables.
//
// 0 = pass-through.

#include "src/frame_pacing.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define NHL_CPU_PAUSE() _mm_pause()
#else
#define NHL_CPU_PAUSE() ((void)0)
#endif

#include "generated/default/nhllegacy_init.h"
#include "src/netplay.h"

#include <rex/cvar.h>
#include <rex/graphics/graphics_system.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DECLARE(int32_t, guest_vblank_rate);
REXCVAR_DECLARE(bool, vsync);

namespace {

constexpr uint32_t kIntervalShift = 8;
constexpr uint32_t kIntervalMask = 0xFu << kIntervalShift;
constexpr int32_t kVblanksPerFrame = 2;
constexpr int32_t kMaxVblankRate = 1000;

// -1 = leave the guest's interval alone.
int32_t g_interval = -1;

// Uncapped: fire a guest vblank as soon as a flip is queued. The GPU waits for
// the previous flip before it renders the next frame (a WAIT_REG_MEM on the
// flip flag that the vblank interrupt clears), so with 1000 Hz vblanks every
// frame stalled the command processor for 0.5 ms on average, up to 1.9 ms:
// measured 150-180 ms per second of its time. NHL_EARLY_VBLANK=0 disables.
bool g_early_vblank = false;

// The interval the game asked for in its last swap (0 before the first).
std::atomic<uint32_t> g_guest_interval{0};

// Interval-2+ scenes paced at the console's rate (see the top of the file).
bool g_pace_guest_interval = false;

// Holds the render thread in Swap until `interval` 60 Hz vblanks have passed
// since the previous paced swap. A swap that is already late starts the count
// again, so a slow frame is not followed by a burst of fast ones.
void PaceGuestInterval(uint32_t interval) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last{};
  if (interval < 2) {
    last = {};
    return;
  }
  const auto period = std::chrono::microseconds(1'000'000 * interval / 60);
  auto now = Clock::now();
  if (last != Clock::time_point{}) {
    const auto due = last + period;
    if (now < due) {
      if (due - now > std::chrono::milliseconds(2))
        std::this_thread::sleep_for(due - now - std::chrono::milliseconds(1));
      while ((now = Clock::now()) < due) NHL_CPU_PAUSE();
    }
    last = now - due < period ? due : now;
  } else {
    last = now;
  }
}

}  // namespace

namespace nhl::frame_pacing {

void Configure(int32_t fps_cap) {
  if (const char* e = std::getenv("NHL_FPS_CAP"); e && *e) {
    fps_cap = int32_t(std::strtol(e, nullptr, 10));
  }
  // Lockstep advances virtual time once per VdSwap, not per simulation tick.
  // Extra swaps would advance both peers' simulation clocks too quickly.
  if (nhl::netplay::Active()) {
    if (fps_cap != 0) {
      REXLOG_WARN("[frame-pacing] ignoring cap {} in lockstep netplay; "
                  "virtual time advances at each swap", fps_cap);
    }
    return;
  }
  if (fps_cap == 0) return;
  int32_t vblank_rate = kMaxVblankRate;
  g_interval = 1;
  if (fps_cap > 0) {
    if (fps_cap > kMaxVblankRate) fps_cap = kMaxVblankRate;
    if (fps_cap * kVblanksPerFrame <= kMaxVblankRate) {
      g_interval = kVblanksPerFrame;
    }
    vblank_rate = fps_cap * g_interval;
    if (vblank_rate > kMaxVblankRate) vblank_rate = kMaxVblankRate;
  }
  // Uncapped must also bypass the host presenter's refresh-rate limit. This
  // runs after persisted V-Sync is loaded and leaves the saved choice intact.
  if (fps_cap < 0) REXCVAR_SET(vsync, false);
  if (fps_cap < 0) {
    const char* e = std::getenv("NHL_EARLY_VBLANK");
    g_early_vblank = !(e && *e == '0');
  }
  {
    const char* e = std::getenv("NHL_PACE_GUEST_INTERVAL");
    g_pace_guest_interval = !(e && *e == '0');
  }
  REXCVAR_SET(guest_vblank_rate, vblank_rate);
  REXLOG_INFO("[frame-pacing] cap {} -> guest vblank {} Hz, present interval {}",
              fps_cap < 0 ? "uncapped" : std::to_string(fps_cap), vblank_rate, g_interval);
}

bool InGameplay() { return g_guest_interval.load(std::memory_order_relaxed) == 1; }

}  // namespace nhl::frame_pacing

// D3D Swap, on the game's render thread. The interval is the one the swap queue
// last saw, a frame or so behind, which only delays the switch by that much.
REX_HOOK_RAW(sub_827F0F38) {
  if (g_pace_guest_interval)
    PaceGuestInterval(g_guest_interval.load(std::memory_order_relaxed));
  __imp__sub_827F0F38(ctx, base);
}

// Swap queue (r3 = swap descriptor; interval in bits 8-11).
REX_HOOK_RAW(sub_827F0D88) {
  const uint32_t asked = (ctx.r3.u32 & kIntervalMask) >> kIntervalShift;
  if (g_guest_interval.exchange(asked, std::memory_order_relaxed) != asked)
    REXLOG_INFO("[frame-pacing] game present interval {}", asked);
  if (g_interval >= 0) {
    const uint32_t desc = ctx.r3.u32;
    ctx.r3.u64 = (desc & ~kIntervalMask) | (uint32_t(g_interval) << kIntervalShift);
  }
  __imp__sub_827F0D88(ctx, base);
  if (g_early_vblank) rex::graphics::RequestEarlyGuestVblank();
}

// D3D's GPU wait poll (sub_827E2BC8: returns r3=1 while the GPU hasn't caught
// up). On the console it delays ~512 cycles (4 x 8 db16cyc) before reading the
// GPU's read pointer; db16cyc compiles to nothing, so the render thread polled
// in a tight loop, ~45% of a core in GPU-bound gameplay, contending with its
// hyper-thread sibling and the GPU for a laptop's power budget. Pause between
// polls instead (~the console's delay; a pause is ~40-140 cycles).
REX_HOOK_RAW(sub_827E2BC8) {
  __imp__sub_827E2BC8(ctx, base);
  if (ctx.r3.u32 != 0) {
    for (int i = 0; i < 8; ++i) NHL_CPU_PAUSE();
  }
}
