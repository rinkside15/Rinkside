#include "name_tags.h"
#include <cctype>
#include <condition_variable>
#include <ctime>
#include <cwchar>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <json.hpp>
#include <mutex>
#include <rex/logging.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <windows.h>
#include <winhttp.h>

namespace nhl::name_tags {
namespace {
using Json = nlohmann::json;
constexpr size_t kLimit = 64 * 1024;

std::optional<uint32_t> ParseRgb(std::string_view text) {
  if (text.size() != 6) return {};
  uint32_t value = 0;
  for (char c : text) {
    const int digit = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
    if (digit < 0) return {};
    value = value << 4 | uint32_t(digit);
  }
  return value;
}

std::optional<uint32_t> Rgb(const Json &tag, const char *key) {
  const auto it = tag.find(key);
  if (it == tag.end() || !it->is_number_integer()) return {};
  const auto value = it->get<int64_t>();
  if (value < 0 || value > 0xFFFFFF) return {};
  return uint32_t(value);
}

struct Internet {
  HINTERNET handle = nullptr;
  explicit Internet(HINTERNET h) : handle(h) {}
  ~Internet() {
    if (handle) WinHttpCloseHandle(handle);
  }
  operator HINTERNET() const { return handle; }
};

struct Server {
  std::wstring host;
  INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
  bool secure = true;
};

std::optional<Server> ConfiguredServer() {
  std::string url;
  if (const char *v = std::getenv("NHL_MATCH_SERVER"); v && *v)
    url = v;
  else if (const char *host = std::getenv("NHL_ONLINE_SERVER"); host && *host)
    url = std::string("https://") + host;
  else
    return {};
  Server server;
  if (url.starts_with("https://")) {
    url.erase(0, 8);
  } else if (url.starts_with("http://")) {
    url.erase(0, 7);
    server.secure = false;
    server.port = INTERNET_DEFAULT_HTTP_PORT;
  }
  url = url.substr(0, url.find('/'));
  if (const auto colon = url.rfind(':'); colon != std::string::npos) {
    server.port = INTERNET_PORT(std::strtoul(url.c_str() + colon + 1, nullptr, 10));
    url.resize(colon);
  }
  if (url.empty() || !server.port) return {};
  server.host.assign(url.begin(), url.end());
  return server;
}

std::wstring Escaped(const std::string &name) {
  std::wstring out;
  for (unsigned char c : name) {  // usernames are [A-Za-z0-9_]; escape anything else
    if (std::isalnum(c) || c == '_') {
      out += wchar_t(c);
    } else {
      wchar_t escaped[4];
      std::swprintf(escaped, 4, L"%%%02X", c);
      out += escaped;
    }
  }
  return out;
}

// GET <path> on the match server -> its JSON object, or nothing.
std::optional<Json> GetJson(const Server &server, const std::wstring &path, DWORD timeout_ms) {
  Internet session(WinHttpOpen(L"Rinkside-NameTags/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session) return {};
  WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
  Internet connection(WinHttpConnect(session, server.host.c_str(), server.port, 0));
  if (!connection) return {};
  Internet request(WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                      server.secure ? WINHTTP_FLAG_SECURE : 0));
  if (!request) return {};
  DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
  DWORD status = 0, size = sizeof(status);
  if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA,
                          0, 0, 0) ||
      !WinHttpReceiveResponse(request, nullptr) ||
      !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                           WINHTTP_NO_HEADER_INDEX) ||
      status != 200)
    return {};
  std::string body;
  for (;;) {
    char bytes[4096];
    DWORD read = 0;
    if (!WinHttpReadData(request, bytes, sizeof(bytes), &read)) return {};
    if (!read) break;
    if (body.size() + read > kLimit) return {};
    body.append(bytes, read);
  }
  auto json = Json::parse(body, nullptr, false);
  if (!json.is_object()) return {};
  return json;
}

bool IsPlayer(const Json &json, const std::string &name) {
  return json.contains("username") && json["username"].is_string() &&
         _stricmp(json["username"].get<std::string>().c_str(), name.c_str()) == 0;
}

// GET /api/players/<gamertag> -> its tag; nothing for a missing or untagged player.
std::optional<Style> Fetch(const Server &server, const std::string &gamertag) {
  const auto json = GetJson(server, L"/api/players/" + Escaped(gamertag), 3000);
  if (!json || !IsPlayer(*json, gamertag)) return {};
  const auto tag = json->find("tag");
  if (tag == json->end() || !tag->is_object()) return {};
  const auto color = Rgb(*tag, "color");
  if (!color) return {};
  return Style{*color, Rgb(*tag, "glow")};
}
class Directory {
public:
  std::optional<Style> Get(std::string_view gamertag) {
    std::string key(gamertag);
    for (auto &c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::lock_guard lock(mutex_);
    if (const auto it = known_.find(key); it != known_.end()) return it->second;
    if (!server_ || pending_.size() >= 16) return {};
    known_.emplace(key, std::nullopt);  // fetched once per session
    pending_.emplace_back(gamertag);
    if (!worker_.joinable()) worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
    wake_.notify_one();
    return {};
  }

private:
  void Run(std::stop_token stop) {
    for (;;) {
      std::string gamertag;
      {
        std::unique_lock lock(mutex_);
        if (!wake_.wait(lock, stop, [this] { return !pending_.empty(); })) return;
        gamertag = std::move(pending_.front());
        pending_.pop_front();
      }
      const auto style = Fetch(*server_, gamertag);
      REXLOG_INFO("[name-tags] {}: {}", gamertag,
                  style ? fmt::format("color {:06X} glow {}", style->color,
                                      style->glow ? fmt::format("{:06X}", *style->glow) : "none")
                        : std::string("no tag"));
      std::string key = gamertag;
      for (auto &c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
      std::lock_guard lock(mutex_);
      known_[key] = style;
    }
  }

  std::optional<Server> server_ = ConfiguredServer();
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::unordered_map<std::string, std::optional<Style>> known_;
  std::deque<std::string> pending_;
  std::jthread worker_;
};
}  // namespace

std::optional<Style> ForGamertag(std::string_view gamertag) {
  static Directory directory;
  if (gamertag.empty()) return {};
  return directory.Get(gamertag);
}

std::optional<Style> TestStyle() {
  static const std::optional<Style> style = []() -> std::optional<Style> {
    const char *v = std::getenv("NHL_NAME_TAG_TEST");
    if (!v || !*v) return {};
    const std::string_view text(v);
    const auto color = ParseRgb(text.substr(0, text.find(',')));
    if (!color) return {};
    Style result{*color};
    if (const auto comma = text.find(','); comma != std::string_view::npos)
      result.glow = ParseRgb(text.substr(comma + 1));
    return result;
  }();
  return style;
}
}  // namespace nhl::name_tags

namespace nhl::name_tags {
std::optional<std::string> LastRankedMessage(const std::string &username) {
  const auto server = ConfiguredServer();
  if (!server || username.empty()) return {};
  const auto json = GetJson(*server, L"/api/players/" + Escaped(username) + L"/last-ranked", 2000);
  if (!json || !IsPlayer(*json, username)) return {};
  const auto number = [&](const char *key) -> std::optional<int64_t> {
    const auto it = json->find(key);
    if (it == json->end() || !it->is_number()) return {};
    return it->get<int64_t>();
  };
  const auto text = [&](const char *key) -> std::string {
    const auto it = json->find(key);
    return it != json->end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  const auto rating = number("rating"), change = number("change"), when = number("time");
  // Only a recent game: the panel isn't a permanent stats display.
  if (!rating || !change || !when || std::time(nullptr) - *when > 7 * 24 * 3600) return {};
  const std::string rank = text("rank"), next = text("next_rank");
  const auto promoted = json->value("promoted", false);
  std::string message;
  if (promoted && rank != "Unranked")
    message = "Promoted to " + rank + "! Rating " + std::to_string(*rating);
  else
    message = "Last ranked game: " + std::string(*change >= 0 ? "+" : "") +
              std::to_string(*change) + " Elo, now " + std::to_string(*rating) +
              (rank.empty() ? "" : " - " + rank);
  if (const auto to_next = number("to_next"); to_next && !next.empty())
    message += ", " + std::to_string(*to_next) + " to " + next;
  if (message.size() > 120) message.resize(120);
  return message;
}
}  // namespace nhl::name_tags