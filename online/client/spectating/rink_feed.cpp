// The website's 3D rink feed: from an operator's observer copy (NHL_RINK_FEED), or from a
// player's own game the match server picked (broadcast.cpp, nhl::rink_feed::SetTarget). See
// documentation/online/spectating-design.md.
// Sample at 20 Hz and send half-second batches. The guest's long axis is Z.
// Rotate world vectors to (Z, Y, -X) for the web rink, retaining legacy player
// rows so servers that don't know the extra fields can still show positions.
//
// It reads guest memory from its own thread, not the sim's: a sample can mix two ticks (a
// display glitch at most). Every read goes through ReadProcessMemory, so a page the guest
// heap released between matches fails the read instead of crashing the game.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <iterator>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/spectating/rink_feed.h"
#include "online/client/profile/account.h"
#include "online/client/match/live_score.h"
#include "online/client/diagnostics/trajectory_body.h"

#pragma comment(lib, "winhttp.lib")

namespace {

constexpr uint32_t kPuck = 0x83C1D274;     // u32: the tPuck
constexpr uint32_t kObjects = 0x83C1D318;  // u32[40]: the players by object index
constexpr uint32_t kAD = 0x83C87508;       // gameplay state block; +0xA8 the tick
constexpr int kHz = 20;
constexpr int kBatch = kHz / 2;
constexpr uint32_t kTeamStrategy = 0x83C1D26C; // as in c1_capture.cpp
constexpr int kMaxPostsInFlight = 3;       // a slow server drops batches, never the game

bool Guest(uint32_t va, uint32_t size) { return va >= 0x40000000u && va < 0xFFFF0000u - size; }

// Big-endian guest words, or nothing when the page isn't readable.
std::optional<uint32_t> U32(uint8_t* base, uint32_t va) {
  if (!Guest(va, 4)) return std::nullopt;
  uint32_t v = 0;
  SIZE_T read = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), REX_RAW_ADDR(va), &v, 4, &read) || read != 4) return std::nullopt;
  return _byteswap_ulong(v);
}

// One copy for the transform and velocity so they refer to the same pose.
struct Motion {
  float x, y, z, vx, vy, vz, qx, qy, qz, qw;
};

bool ReadMotion(uint8_t* base, uint32_t object, float scale, Motion& m) {
  if (!Guest(object, 0x24)) return false;
  const uint32_t body = U32(base, object + 0x20).value_or(0);
  uint32_t data[24];
  SIZE_T read = 0;
  if (!Guest(body, sizeof(data)) ||
      !ReadProcessMemory(GetCurrentProcess(), REX_RAW_ADDR(body), data, sizeof(data), &read) ||
      read != sizeof(data) || !nhl::trajectory::BodySize(_byteswap_ulong(data[0]))) return false;
  auto f = [&](unsigned offset) { return std::bit_cast<float>(_byteswap_ulong(data[offset / 4])); };
  constexpr unsigned pos = nhl::trajectory::kPosition, vel = nhl::trajectory::kVelocity;
  m = {f(pos + 8) * scale, f(pos + 4) * scale, -f(pos) * scale,
       f(vel + 8) * scale, f(vel + 4) * scale, -f(vel) * scale,
       f(0x20), f(0x24), f(0x28), f(0x2c)};
  for (float v : {m.x, m.y, m.z, m.vx, m.vy, m.vz, m.qx, m.qy, m.qz, m.qw})
    if (!std::isfinite(v) || std::fabs(v) > 1000) return false;
  return true;
}

// "1st".."3rd" -> 1..3, "OT" -> 4, "2OT" -> 5; 0 for anything else ("SO", "Final").
int PeriodNumber(const std::string& p) {
  if (p == "OT") return 4;
  if (p.size() >= 3 && std::isdigit(static_cast<unsigned char>(p[0]))) {
    const int n = p[0] - '0';
    if (p.substr(1) == "OT") return 3 + n;
    if (n >= 1 && n <= 3) return n;
  }
  return 0;
}

// "12:34" -> 754, "45.3" -> 45.3; negative when there is none.
double ClockSeconds(const std::string& c) {
  if (c.empty()) return -1;
  const size_t colon = c.find(':');
  if (colon != std::string::npos) return std::atoi(c.c_str()) * 60 + std::atoi(c.c_str() + colon + 1);
  return std::atof(c.c_str());
}

// One sample as JSON, or "" when no match is on (no puck).
std::string Sample(uint8_t* base, float scale) {
  Motion puck;
  if (!ReadMotion(base, U32(base, kPuck).value_or(0), scale, puck)) return {};
  std::string players, poses;
  for (unsigned side = 0; side < 2; ++side) {
    const uint32_t strategy = U32(base, kTeamStrategy + side * 4).value_or(0);
    if (!Guest(strategy, 0x1c4)) continue;
    // TeamStrategy holds the on-ice object pointers. Roster indices stay
    // stable across line changes. Never send guest addresses or bench bodies.
    uint32_t active[7]{};
    for (unsigned slot = 0; slot < 7; ++slot)
      active[slot] = U32(base, strategy + 0x1A8 + slot * 4).value_or(0);
    for (unsigned n = 0; n < 20; ++n) {
      const uint32_t object = U32(base, kObjects + 4 * (side * 20 + n)).value_or(0);
      if (!object || std::find(std::begin(active), std::end(active), object) == std::end(active)) continue;
      Motion m;
      if (!ReadMotion(base, object, scale, m)) continue;
      const bool goalie = U32(base, object + 0x28).value_or(0) == 1;
      float height = 1;
      if (!goalie) {
        const uint32_t info = U32(base, object + 0xb0).value_or(0);
        const auto value = std::bit_cast<float>(U32(base, info + 0x1c).value_or(0));
        if (value >= .9f && value <= 1.12f) height = value;
      }
      players += fmt::format("{}[{},{},{:.3f},{:.3f}]", players.empty() ? "" : ",", side, n, m.x, m.z);
      poses += fmt::format("{}[{:.3f},{:.2f},{:.2f},{:.2f},{:.3f},{:.3f},{:.3f},{:.3f},{},{:.2f}]",
          poses.empty() ? "" : ",", m.y, m.vx, m.vy, m.vz, m.qx, m.qy, m.qz, m.qw, int(goalie), height);
    }
  }
  if (players.empty()) return {};
  std::string tail = R"("score":null,"period":null,"clock":null)";
  if (const auto board = nhl::live_score::Shown()) {
    const int period = PeriodNumber(board->period);
    const double clock = ClockSeconds(board->clock);
    tail = fmt::format(R"("score":[{},{}],"period":{},"clock":{})", board->home_score, board->away_score,
                       period ? std::to_string(period) : "null",
                       clock >= 0 ? fmt::format("{:.1f}", clock) : "null");
  }
  return fmt::format(R"({{"puck":[{:.3f},{:.3f},{:.3f}],"velocity":[{:.2f},{:.2f},{:.2f}],"players":[{}],"poses":[{}],{}}})",
                     puck.x, puck.y, puck.z, puck.vx, puck.vy, puck.vz, players, poses, tail);
}

struct Target {
  std::wstring host, path;
  INTERNET_PORT port = 0;
  bool secure = false;
  std::wstring key_header;
};

std::optional<Target> ParseTarget(const char* base_url, const char* key, const std::string& game) {
  std::wstring url(base_url, base_url + std::strlen(base_url));
  while (!url.empty() && url.back() == L'/') url.pop_back();
  url += L"/api/rink/" + std::wstring(game.begin(), game.end());
  URL_COMPONENTS uc{sizeof(uc)};
  wchar_t host[256] = {}, path[1024] = {};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 255;
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = 1023;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return std::nullopt;
  Target t;
  t.host = host;
  t.path = path;
  t.port = uc.nPort;
  t.secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
  t.key_header = L"Content-Type: application/json\r\nX-Rink-Key: " + std::wstring(key, key + std::strlen(key)) + L"\r\n";
  return t;
}

// Blocks for up to a few seconds: run on its own thread.
int Post(const Target& t, const std::string& body) {
  DWORD status = 0, size = sizeof(status);
  HINTERNET session = WinHttpOpen(L"Rinkside-RinkFeed/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  HINTERNET conn = session ? WinHttpConnect(session, t.host.c_str(), t.port, 0) : nullptr;
  HINTERNET req = conn ? WinHttpOpenRequest(conn, L"POST", t.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, t.secure ? WINHTTP_FLAG_SECURE : 0)
                       : nullptr;
  if (req) {
    WinHttpSetTimeouts(req, 3000, 3000, 3000, 3000);
    if (WinHttpSendRequest(req, t.key_header.c_str(), DWORD(-1), (LPVOID)body.data(), DWORD(body.size()),
                           DWORD(body.size()), 0) &&
        WinHttpReceiveResponse(req, nullptr))
      WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                          &status, &size, WINHTTP_NO_HEADER_INDEX);
  }
  if (req) WinHttpCloseHandle(req);
  if (conn) WinHttpCloseHandle(conn);
  if (session) WinHttpCloseHandle(session);
  return int(status);
}

std::atomic<int> g_in_flight{0}, g_failures{0};

// Where batches go now: set once by the operator's environment, or by the broadcaster as the
// server picks and drops this game. None: not sampling.
std::mutex g_target_mutex;
std::optional<Target> g_target;
std::atomic<bool> g_running{false};

std::optional<Target> CurrentTarget() {
  std::lock_guard lock(g_target_mutex);
  return g_target;
}

void Run() {
  // The guest's memory (and the log) exist once the runtime is up.
  uint8_t* base = nullptr;
  while (!base) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (auto* ks = REX_KERNEL_STATE(); ks && ks->memory()) base = ks->memory()->virtual_membase();
  }
  const char* scale_env = std::getenv("NHL_RINK_FEED_SCALE");
  const float scale = scale_env && *scale_env ? float(std::atof(scale_env)) : 1.0f;
  std::string samples;
  int count = 0;
  uint32_t first_tick = 0;
  std::wstring batch_key, batch_path;
  auto next = std::chrono::steady_clock::now();
  for (;;) {
    const auto target = CurrentTarget();
    if (!target) {
      // Off (no player picked, between matches): nothing read from the game.
      samples.clear(), count = 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      next = std::chrono::steady_clock::now();
      continue;
    }
    next = std::max(next + std::chrono::milliseconds(1000 / kHz), std::chrono::steady_clock::now());
    std::this_thread::sleep_until(next);
    if (target->key_header != batch_key || target->path != batch_path) {
      batch_key = target->key_header;
      batch_path = target->path;
      samples.clear();
      count = 0;
    }
    const std::string s = Sample(base, scale);
    if (!s.empty()) {
      if (!count) first_tick = U32(base, kAD + 0xA8).value_or(0);
      samples += (count ? "," : "") + s;
      ++count;
    }
    if (count < kBatch) {
      // Between matches nothing is sampled: a half-filled batch from the last one is dropped.
      if (s.empty()) samples.clear(), count = 0;
      continue;
    }
    std::string body = fmt::format(R"({{"t":{},"hz":{},"samples":[{}]}})", first_tick, kHz, samples);
    samples.clear();
    count = 0;
    if (g_in_flight >= kMaxPostsInFlight) continue;
    ++g_in_flight;
    std::thread([t = *target, body = std::move(body)] {
      auto current = CurrentTarget();
      if (!current || current->key_header != t.key_header || current->path != t.path) {
        --g_in_flight;
        return;
      }
      const int status = Post(t, body);
      // A log line for the first failure and every 60th after, not one a second.
      if (status != 200 && g_failures++ % 60 == 0) REXLOG_WARN("[rink-feed] post answered {}", status);
      --g_in_flight;
    }).detach();
  }
}

void StartOnce() {
  if (!g_running.exchange(true)) std::thread(Run).detach();
}

// The operator's observer copy: starts with the process when NHL_RINK_FEED is set (no hook:
// nothing else changes).
[[maybe_unused]] const bool g_started = [] {
  const char* feed = std::getenv("NHL_RINK_FEED");
  if (!feed || !*feed) return false;
  const char* key = std::getenv("NHL_RINK_FEED_KEY");
  const char* token = std::getenv("NHL_OBSERVER_TOKEN");
  const std::string game = token ? std::string(token).substr(0, std::string(token).find(':')) : "";
  const bool digits = !game.empty() && game.size() <= 20 && game.find_first_not_of("0123456789") == std::string::npos;
  g_target = digits && key && *key ? ParseTarget(feed, key, game) : std::nullopt;
  if (!g_target) return false;  // logged by nobody yet: the log isn't up; see SetTarget for players
  StartOnce();
  return true;
}();

}  // namespace

namespace nhl::rink_feed {

void SetTarget(uint64_t game_id, const std::string& key) {
  std::optional<Target> target;
  if (game_id && !key.empty()) {
    const std::string url = nhl::account::MatchServerUrl();
    if (!url.empty()) target = ParseTarget(url.c_str(), key.c_str(), std::to_string(game_id));
  }
  {
    std::lock_guard lock(g_target_mutex);
    const bool was = g_target.has_value();
    if (was == target.has_value() && (!was || g_target->path == target->path)) {
      g_target = target;  // same game: a new key at most
      return;
    }
    g_target = target;
  }
  if (target) {
    REXLOG_INFO("[rink-feed] game {}: sending the website's 3D rink at {} Hz", game_id, kHz);
    StartOnce();
  } else {
    REXLOG_INFO("[rink-feed] stopped");
  }
}

}  // namespace nhl::rink_feed
