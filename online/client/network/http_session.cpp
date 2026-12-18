#include "online/client/network/http_session.h"

namespace nhl {
HINTERNET HttpSession() {
  static const HINTERNET session = WinHttpOpen(L"Rinkside/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  return session;
}
}  // namespace nhl
