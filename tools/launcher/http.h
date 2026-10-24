// Minimal blocking JSON-over-HTTP(S) client on WinHTTP, for the launcher's
// calls to the match server. Call from worker threads, never the UI thread.

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <string>

#include "json.hpp"

#pragma comment(lib, "winhttp.lib")

namespace launcher {

using json = nlohmann::json;

struct HttpResult {
  int status = 0;     // HTTP status, 0 = transport failure
  json body;          // parsed JSON body (null if none / not JSON)
  std::string raw;    // the body as received (binary downloads)
  std::string error;  // human-readable failure ("" on 2xx)
  bool ok() const { return status >= 200 && status < 300; }
};

inline std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

inline std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// method: "GET" / "POST" / "DELETE"; base: "http(s)://host[:port]"; path: "/api/...".
// `raw` (with its content type) is sent as is instead of a JSON body.
inline HttpResult Request(const std::string& method, const std::string& base,
                          const std::string& path, const json* body = nullptr,
                          const std::string& token = {}, const std::string* raw = nullptr,
                          const wchar_t* content_type = L"application/json") {
  HttpResult r;
  std::wstring url = Widen(base + path);
  URL_COMPONENTS uc{sizeof(uc)};
  wchar_t host[256] = {}, upath[2048] = {};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 255;
  uc.lpszUrlPath = upath;
  uc.dwUrlPathLength = 2047;
  uc.dwSchemeLength = 1;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
    r.error = "bad server address";
    return r;
  }
  const bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;
  HINTERNET session = WinHttpOpen(L"NHLLegacyLauncher/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  HINTERNET conn = session ? WinHttpConnect(session, host, uc.nPort, 0) : nullptr;
  HINTERNET req = conn ? WinHttpOpenRequest(conn, Widen(method).c_str(), upath, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            https ? WINHTTP_FLAG_SECURE : 0)
                       : nullptr;
  if (req) {
    WinHttpSetTimeouts(req, 5000, 5000, 10000, 60000);
    DWORD gzip = WINHTTP_DECOMPRESSION_FLAG_GZIP;  // update downloads come compressed
    WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &gzip, sizeof(gzip));
  }
  std::wstring headers = std::wstring(L"Content-Type: ") + content_type + L"\r\n";
  if (!token.empty()) headers += L"Authorization: Bearer " + Widen(token) + L"\r\n";
  std::string payload = raw ? *raw : body ? body->dump() : std::string();
  bool sent = req && WinHttpSendRequest(req, headers.c_str(), DWORD(-1L),
                                        payload.empty() ? WINHTTP_NO_REQUEST_DATA : payload.data(),
                                        DWORD(payload.size()), DWORD(payload.size()), 0) &&
              WinHttpReceiveResponse(req, nullptr);
  if (sent) {
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
    r.status = int(status);
    std::string data;
    for (;;) {
      DWORD avail = 0;
      if (!WinHttpQueryDataAvailable(req, &avail) || !avail) break;
      std::string chunk(avail, '\0');
      DWORD read = 0;
      if (!WinHttpReadData(req, chunk.data(), avail, &read) || !read) break;
      data.append(chunk.data(), read);
    }
    r.body = json::parse(data, nullptr, /*allow_exceptions=*/false);
    r.raw = std::move(data);
    if (r.body.is_discarded()) r.body = nullptr;
    if (!r.ok()) {
      r.error = r.body.is_object() && r.body.contains("error")
                    ? r.body["error"].get<std::string>()
                    : "server error " + std::to_string(r.status);
    }
  } else {
    r.error = "can't reach the server";
  }
  if (req) WinHttpCloseHandle(req);
  if (conn) WinHttpCloseHandle(conn);
  if (session) WinHttpCloseHandle(session);
  return r;
}

}  // namespace launcher
