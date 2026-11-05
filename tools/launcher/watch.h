// Watching a game (docs/spectating.md): rinkside://watch links from the website and the
// launcher's own Watch buttons. The link carries an observer the match server minted:
//   rinkside://watch?name=<@Observer1>&token=<token>&stream=<relay host:port>&mode=<mode>
// The launcher registers the rinkside scheme for the current user (HKCU, no admin) and
// starts the game with it as NHL_OBSERVER_* (src/online/observer*).

#pragma once

#include <cctype>
#include <cstring>
#include <map>
#include <optional>
#include <string>

#include "tools/launcher/http.h"

#pragma comment(lib, "advapi32.lib")

namespace launcher {

struct WatchLink {
  std::string name, token, stream, mode;
};

inline std::string UrlDecode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
      out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
      i += 2;
    } else {
      out += s[i] == '+' ? ' ' : s[i];
    }
  }
  return out;
}

// Every field checked: a link can come from any web page, and its values become the game's
// environment.
inline std::optional<WatchLink> ParseWatchLink(const std::string& url) {
  const std::string prefix = "rinkside://watch?";
  if (url.size() > 2048 || url.compare(0, prefix.size(), prefix) != 0) {
    // Browsers may add a slash before the query: rinkside://watch/?...
    if (url.compare(0, 18, "rinkside://watch/?") != 0) return std::nullopt;
  }
  std::map<std::string, std::string> q;
  const std::string query = url.substr(url.find('?') + 1);
  for (size_t at = 0; at <= query.size();) {
    size_t end = query.find('&', at);
    if (end == std::string::npos) end = query.size();
    const std::string pair = query.substr(at, end - at);
    const size_t eq = pair.find('=');
    if (eq != std::string::npos) q[UrlDecode(pair.substr(0, eq))] = UrlDecode(pair.substr(eq + 1));
    at = end + 1;
  }
  const auto only = [](const std::string& s, const char* extra, size_t most) {
    if (s.empty() || s.size() > most) return false;
    for (unsigned char c : s)
      if (!std::isalnum(c) && !std::strchr(extra, c)) return false;
    return true;
  };
  WatchLink w{q["name"], q["token"], q["stream"], q["mode"]};
  if (w.name.size() < 2 || w.name[0] != '@' || !only(w.name.substr(1), "_", 31)) return std::nullopt;
  if (!only(w.token, ":@_-.", 512)) return std::nullopt;
  const size_t colon = w.stream.rfind(':');
  if (!only(w.stream, ".-:", 260) || colon == std::string::npos || colon + 1 == w.stream.size() ||
      w.stream.find_first_not_of("0123456789", colon + 1) != std::string::npos)
    return std::nullopt;
  if (w.mode != "teamplay" && w.mode != "versus" && w.mode != "hut") return std::nullopt;
  return w;
}

// The game's environment for an observer copy (contract C4), on top of the launcher's own.
inline void AddWatchEnv(const WatchLink& w, std::map<std::wstring, std::wstring>& env) {
  env[L"NHL_PROFILE_NAME"] = Widen(w.name);
  env[L"NHL_OBSERVER"] = L"1";
  env[L"NHL_OBSERVER_TOKEN"] = Widen(w.token);
  env[L"NHL_OBSERVER_STREAM"] = Widen(w.stream);
  env[L"NHL_OBSERVER_MODE"] = Widen(w.mode);
}

// HKCU\Software\Classes\rinkside: "rinkside://..." opens `exe` with the link as its argument.
// The launcher that ran last owns the scheme.
inline void RegisterScheme(const std::wstring& exe) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\rinkside", 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                      nullptr) != ERROR_SUCCESS)
    return;
  const auto set = [](HKEY k, const wchar_t* name, const std::wstring& value) {
    RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                   DWORD((value.size() + 1) * sizeof(wchar_t)));
  };
  set(key, nullptr, L"URL:RinkSide");
  set(key, L"URL Protocol", L"");
  HKEY command = nullptr;
  if (RegCreateKeyExW(key, L"shell\\open\\command", 0, nullptr, 0, KEY_WRITE, nullptr, &command, nullptr) ==
      ERROR_SUCCESS) {
    set(command, nullptr, L"\"" + exe + L"\" \"%1\"");
    RegCloseKey(command);
  }
  RegCloseKey(key);
}

}  // namespace launcher
