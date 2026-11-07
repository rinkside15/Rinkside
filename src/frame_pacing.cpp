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
// 0 = pass-through.

#include "src/frame_pacing.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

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

// Uncapped menus: the game asks for interval 2 (30 fps) in menus, and Uncapped
// turned that into 220-550 fps of menu frames nobody can see, a full core or
// more of render work. There Uncapped waits 7 of the 1000 Hz vblanks per frame
// instead (~143 fps). Gameplay (interval 1) stays uncapped.
// NHL_MENU_UNCAPPED=1 restores the old behavior.
constexpr uint32_t kUncappedMenuInterval = 7;
bool g_uncapped_menus_capped = false;

// The interval the game asked for in its last swap (0 before the first).
std::atomic<uint32_t> g_guest_interval{0};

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
    const char* m = std::getenv("NHL_MENU_UNCAPPED");
    g_uncapped_menus_capped = !(m && *m == '1');
  }
  REXCVAR_SET(guest_vblank_rate, vblank_rate);
  REXLOG_INFO("[frame-pacing] cap {} -> guest vblank {} Hz, present interval {}",
              fps_cap < 0 ? "uncapped" : std::to_string(fps_cap), vblank_rate, g_interval);
}

bool InGameplay() { return g_guest_interval.load(std::memory_order_relaxed) == 1; }

}  // namespace nhl::frame_pacing

// Swap queue (r3 = swap descriptor; interval in bits 8-11).
REX_HOOK_RAW(sub_827F0D88) {
  const uint32_t asked = (ctx.r3.u32 & kIntervalMask) >> kIntervalShift;
  if (g_guest_interval.exchange(asked, std::memory_order_relaxed) != asked)
    REXLOG_INFO("[frame-pacing] game present interval {}", asked);
  const bool capped_menu = g_uncapped_menus_capped && asked > 1;
  if (g_interval >= 0) {
    const uint32_t interval = capped_menu ? kUncappedMenuInterval : uint32_t(g_interval);
    const uint32_t desc = ctx.r3.u32;
    ctx.r3.u64 = (desc & ~kIntervalMask) | (interval << kIntervalShift);
  }
  __imp__sub_827F0D88(ctx, base);
  // An early vblank would flip a capped menu frame at once.
  if (g_early_vblank && !capped_menu) rex::graphics::RequestEarlyGuestVblank();
}

// D3D's GPU wait poll (sub_827E2BC8: returns r3=1 while the GPU hasn't caught
// up). On the console it delays ~512 cycles (4 x 8 db16cyc) before reading the
// GPU's read pointer; db16cyc compiles to nothing, so the render thread polled
// in a tight loop. Pauses between polls (~the console's delay) still left the
// guest render thread at 97% of a core at a 60 fps cap (2026-11-06 profile):
// it waits for the GPU, which waits for the vblank, for most of each frame.
// So a wait spins with pauses for its first 50 us (short waits stay exact),
// then sleeps 100 us between polls on a high-resolution timer.
// NHL_GPU_POLL_SLEEP=0 keeps the pause-only spin.
namespace {
constexpr auto kPollSpin = std::chrono::microseconds(50);
constexpr LONGLONG kPollSleep = -1000;  // 100 us, relative, in 100 ns units

bool PollSleepOn() {
  static const bool on = [] {
    const char* e = std::getenv("NHL_GPU_POLL_SLEEP");
    return !(e && *e == '0');
  }();
  return on;
}

// Waits kPollSleep on a per-thread high-resolution timer (Windows 10 1803+).
bool PollSleep() {
  thread_local HANDLE timer = CreateWaitableTimerExW(
      nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = kPollSleep;
  return timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0) &&
         WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0;
}
}  // namespace

REX_HOOK_RAW(sub_827E2BC8) {
  __imp__sub_827E2BC8(ctx, base);
  thread_local bool waiting = false;
  thread_local std::chrono::steady_clock::time_point wait_start;
  if (ctx.r3.u32 == 0) {
    waiting = false;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!waiting) {
    waiting = true;
    wait_start = now;
  }
  if (PollSleepOn() && now - wait_start >= kPollSpin && PollSleep()) return;
  for (int i = 0; i < 8; ++i) NHL_CPU_PAUSE();
}
