// Taskbar flash for a player tabbed out while an online match is found or loads:
// the button flashes until the window is brought to the front (FLASHW_TIMERNOFG).
#include "online/client/social/attention.h"

#include <atomic>
#include <chrono>
#include <cstdlib>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/logging.h>

namespace nhl::attention {
namespace {
std::atomic<int64_t> g_last_flash_ms{0};

HWND MainWindow() {
  struct Search { DWORD pid; HWND hwnd; } search{GetCurrentProcessId(), nullptr};
  EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
    auto* s = reinterpret_cast<Search*>(param);
    DWORD pid = 0;
    if (GetWindowThreadProcessId(hwnd, &pid) == 0 || pid != s->pid ||
        !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr ||
        hwnd == GetConsoleWindow())  // a dev build's log console is ours too
      return TRUE;
    s->hwnd = hwnd;
    return FALSE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.hwnd;
}
}  // namespace

void Request(const char* why) {
  static const bool disabled = [] {
    const char* value = std::getenv("NHL_NO_TASKBAR_FLASH");
    return value && *value && *value != '0';
  }();
  if (disabled) return;

  const HWND hwnd = MainWindow();
  if (!hwnd || (GetForegroundWindow() == hwnd && !IsIconic(hwnd))) return;

  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t last = g_last_flash_ms.load(std::memory_order_relaxed);
  do {
    if (last && now - last < 5000) return;
  } while (!g_last_flash_ms.compare_exchange_weak(last, now, std::memory_order_relaxed));

  FLASHWINFO info{sizeof(info), hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
  FlashWindowEx(&info);
  REXLOG_INFO("[attention] taskbar flash: {}", why ? why : "unspecified");
}
}  // namespace nhl::attention
