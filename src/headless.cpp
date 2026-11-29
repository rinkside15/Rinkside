// NHL_HEADLESS=1 (test runs): the game's window opens far off-screen, without a taskbar
// button, and is never activated, so test copies run unseen and never take focus. It still
// renders as usual (frame loop, pacing, window shots). A WH_CBT hook on the UI thread,
// installed before the SDK creates the window, sees its creation and every activation.
#include "src/headless.h"

#include <cstdlib>
#include <cstring>
#include <cwchar>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/logging.h>

namespace nhl::headless {
namespace {
HHOOK g_hook = nullptr;

bool IsGameWindow(HWND hwnd) {
  wchar_t cls[32] = {};
  return GetClassNameW(hwnd, cls, 32) > 0 && std::wcscmp(cls, L"RexWindowClass") == 0;
}

LRESULT CALLBACK Cbt(int code, WPARAM wp, LPARAM lp) {
  if (code == HCBT_CREATEWND && IsGameWindow(HWND(wp))) {
    CREATESTRUCTW* cs = reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
    cs->x = -20000;  // beyond any monitor (one left of the main monitor has negative x)
    cs->y = -20000;
    cs->dwExStyle = (cs->dwExStyle & ~DWORD(WS_EX_APPWINDOW)) | WS_EX_TOOLWINDOW;  // no taskbar button
  } else if (code == HCBT_ACTIVATE && IsGameWindow(HWND(wp))) {
    return 1;  // refused: the user's window keeps the focus
  }
  return CallNextHookEx(g_hook, code, wp, lp);
}
}  // namespace

void InstallIfRequested() {
  const char* e = std::getenv("NHL_HEADLESS");
  if (!e || std::strcmp(e, "1") != 0) return;
  g_hook = SetWindowsHookExW(WH_CBT, Cbt, nullptr, GetCurrentThreadId());
  if (g_hook) {
    REXLOG_INFO("[headless] NHL_HEADLESS=1: the window opens off-screen, without a taskbar button or focus");
  } else {
    REXLOG_WARN("[headless] NHL_HEADLESS=1 ignored: SetWindowsHookExW failed ({})", GetLastError());
  }
}
}  // namespace nhl::headless
