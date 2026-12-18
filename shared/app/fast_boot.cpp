// Fast boot. From module launch to the main menu the game spends ~15 s waiting on
// its own clock, not working: its frontend loads one UI file every 4-6 frames of
// the fixed 60 Hz main loop (~5 s of the splash), the legal screen stays up ~5 s
// and the title animates ~5 s before it takes START. Running the guest clock
// faster (the SDK's guest time scalar) shortens all of it; the splash's clouds and
// the title animation play faster, which is why it is off by default.
#include "shared/app/fast_boot.h"

#include <atomic>
#include <cstdlib>

#include <rex/chrono/clock.h>
#include <rex/logging.h>

namespace nhl::fast_boot {
namespace {
std::atomic<bool> g_active{false};
}

void Start() {
  const char* v = std::getenv("NHL_FAST_BOOT");
  const double speed = v ? std::atof(v) : 0.0;
  if (speed <= 1.0) return;
  rex::chrono::Clock::set_guest_time_scalar(speed);
  g_active = true;
  REXLOG_INFO("[fast-boot] guest clock x{} until the main menu", speed);
}

void OnAssetOpen(std::string_view path) {
  if (!g_active.load(std::memory_order_relaxed) ||
      path.find("nhlmainmenubackground.big") == std::string_view::npos)
    return;
  if (g_active.exchange(false)) {
    rex::chrono::Clock::set_guest_time_scalar(1.0);
    REXLOG_INFO("[fast-boot] main menu: guest clock back to x1");
  }
}
}  // namespace nhl::fast_boot
