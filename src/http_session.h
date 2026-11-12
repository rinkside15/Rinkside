// The process's one WinHTTP session, for the match server and picture requests.
// WinHTTP keeps finished connections alive per session, so requests through this
// one reuse their TCP+TLS connection instead of shaking hands every time. Set
// timeouts on each request handle. Never closed; null if WinHTTP is unavailable.
#pragma once

#include <windows.h>
#include <winhttp.h>

namespace nhl {
HINTERNET HttpSession();
}  // namespace nhl
