// NHL_HEADLESS=1 (test runs): the game's window is cloaked by DWM, has no taskbar button and is
// never activated, so test copies run unseen and never take focus. Cloaked, DWM still composes
// it: Windows keeps painting it (RinkSide's overlay draws in its paints, the invite list among
// it) and its presents run as usual. Off-screen was tried first: an off-screen window is never
// painted, so the overlay froze while the game ran on. A WH_CBT hook on the UI thread, installed
// before the SDK creates the window, sees its creation and every activation.
#include "shared/diagnostics/headless.h"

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
#include <dwmapi.h>

#include <rex/logging.h>

namespace nhl::headless {
namespace {
HHOOK g_hook = nullptr;
HHOOK g_created_hook = nullptr;

bool IsGameWindow(HWND hwnd) {
  wchar_t cls[32] = {};
  return GetClassNameW(hwnd, cls, 32) > 0 && std::wcscmp(cls, L"RexWindowClass") == 0;
}

LRESULT CALLBACK Cbt(int code, WPARAM wp, LPARAM lp) {
  const HWND hwnd = HWND(wp);
  if (code == HCBT_CREATEWND && IsGameWindow(hwnd)) {
    // The window has the SDK's styles by now (a changed CREATESTRUCT is not applied): no
    // taskbar button instead of its WS_EX_APPWINDOW.
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE,
                      (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_APPWINDOW)) | WS_EX_TOOLWINDOW);
  } else if (code == HCBT_ACTIVATE && IsGameWindow(hwnd)) {
    return 1;  // refused: the user's window keeps the focus
  }
  return CallNextHookEx(g_hook, code, wp, lp);
}

// Cloaked once its WM_CREATE has run, before the SDK first shows it: DWM refuses a window still
// being created (E_HANDLE at HCBT_CREATEWND).
LRESULT CALLBACK Created(int code, WPARAM wp, LPARAM lp) {
  const auto* m = reinterpret_cast<const CWPRETSTRUCT*>(lp);
  if (code == HC_ACTION && m->message == WM_CREATE && IsGameWindow(m->hwnd)) {
    const BOOL cloak = TRUE;
    if (HRESULT hr = DwmSetWindowAttribute(m->hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak)); FAILED(hr)) {
      REXLOG_WARN("[headless] cloaking the window failed ({:#x}): it shows", static_cast<unsigned>(hr));
    }
  }
  return CallNextHookEx(g_created_hook, code, wp, lp);
}
}  // namespace

void InstallIfRequested() {
  const char* e = std::getenv("NHL_HEADLESS");
  if (!e || std::strcmp(e, "1") != 0) return;
  g_hook = SetWindowsHookExW(WH_CBT, Cbt, nullptr, GetCurrentThreadId());
  g_created_hook = SetWindowsHookExW(WH_CALLWNDPROCRET, Created, nullptr, GetCurrentThreadId());
  if (g_hook && g_created_hook) {
    REXLOG_INFO("[headless] NHL_HEADLESS=1: the window is cloaked, without a taskbar button or focus");
  } else {
    REXLOG_WARN("[headless] NHL_HEADLESS=1 ignored: SetWindowsHookExW failed ({})", GetLastError());
  }
}
}  // namespace nhl::headless
