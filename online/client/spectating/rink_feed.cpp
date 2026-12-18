// The website's live 2D rink (documentation/online/spectating-design.md, contract C6). An observer copy started with
// NHL_RINK_FEED=<match server base URL> and NHL_RINK_FEED_KEY=<key> samples the puck and
// the 40 players 10 times a second, with the on-screen scoreboard (online/client/match/live_score.h), and
// posts a second of samples at a time to POST <base>/api/rink/<gameId> (header X-Rink-Key).
// The game id is the first field of NHL_OBSERVER_TOKEN. Off without NHL_RINK_FEED.
//
// Body: {"t": <tick of the first sample>, "hz": 10, "samples": [{"puck": [x, y, z],
//        "players": [[side, num, x, y], ...], "score": [home, away], "period": p,
//        "clock": s}, ...]}; score, period and clock are null until a scoreboard shows.
//
// What it reads (the same objects online/client/diagnostics/probe_digest.cpp hashes):
//   puck:     the tPuck (*0x83C1D274), its trajectory body (object +0x20) +0x30/+0x34/+0x38
//   players:  *0x83C1D318[0..39], the same body fields; 0-19 team 0 (home), 20-39 team 1
//             (away); 18, 19, 38, 39 the goalies (probe_digest.cpp)
//   tick:     AD 0x83C87508 +0xA8
// A player is sent as [side, index within the team (0-19), world x, world z]: world y is
// height (the sync value adds floor(x) + floor(z), desync_trace.cpp). The puck keeps all three.
//
// HYPOTHESIS: world units are metres with x along the rink's length, so the website draws
//   them on a 61 x 26 m rink. NHL_RINK_FEED_SCALE multiplies every coordinate (e.g. 0.3048
//   if they turn out to be feet); D2 confirms the units.
// HYPOTHESIS: "t" should be the relay tick; this copy sends its own sim tick (AD +0xA8), which
//   only has to grow for the match server and the website (neither compares it to the relay's).
// HYPOTHESIS: players off the ice (the bench, the penalty box) stand outside the boards; the
//   website draws only points inside them. The number is not the jersey number (not located).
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

#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <thread>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/match/live_score.h"
#include "online/client/diagnostics/trajectory_body.h"

#pragma comment(lib, "winhttp.lib")

namespace {

constexpr uint32_t kPuck = 0x83C1D274;     // u32: the tPuck
constexpr uint32_t kObjects = 0x83C1D318;  // u32[40]: the players by object index
constexpr uint32_t kAD = 0x83C87508;       // gameplay state block; +0xA8 the tick
constexpr int kHz = 10;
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

// Position x, y, z of an object's trajectory body, scaled.
bool Position(uint8_t* base, uint32_t object, float scale, float out[3]) {
  const auto body = U32(base, object + 0x20);
  if (!body || !nhl::trajectory::BodySize(U32(base, *body).value_or(0))) return false;
  for (int i = 0; i < 3; ++i) {
    const auto w = U32(base, *body + nhl::trajectory::kPosition + 4 * uint32_t(i));
    if (!w) return false;
    out[i] = std::bit_cast<float>(*w) * scale;
    if (!std::isfinite(out[i]) || std::fabs(out[i]) > 1000) return false;
  }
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
  float puck[3];
  const auto tpuck = U32(base, kPuck);
  if (!tpuck || !Position(base, *tpuck, scale, puck)) return {};
  std::string players;
  for (uint32_t i = 0; i < 40; ++i) {
    float p[3];
    const auto object = U32(base, kObjects + 4 * i);
    if (!object || !Position(base, *object, scale, p)) continue;
    players += fmt::format("{}[{},{},{:.2f},{:.2f}]", players.empty() ? "" : ",", i / 20, i % 20, p[0], p[2]);
  }
  std::string tail = R"("score":null,"period":null,"clock":null)";
  if (const auto board = nhl::live_score::Shown()) {
    const int period = PeriodNumber(board->period);
    const double clock = ClockSeconds(board->clock);
    tail = fmt::format(R"("score":[{},{}],"period":{},"clock":{})", board->home_score, board->away_score,
                       period ? std::to_string(period) : "null",
                       clock >= 0 ? fmt::format("{:.1f}", clock) : "null");
  }
  return fmt::format(R"({{"puck":[{:.2f},{:.2f},{:.2f}],"players":[{}],{}}})", puck[0], puck[1], puck[2], players, tail);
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

void Run() {
  // The guest's memory (and the log) exist once the runtime is up.
  uint8_t* base = nullptr;
  while (!base) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (auto* ks = REX_KERNEL_STATE(); ks && ks->memory()) base = ks->memory()->virtual_membase();
  }
  const char* key = std::getenv("NHL_RINK_FEED_KEY");
  const char* token = std::getenv("NHL_OBSERVER_TOKEN");
  const std::string game = token ? std::string(token).substr(0, std::string(token).find(':')) : "";
  const bool digits = !game.empty() && game.size() <= 20 && game.find_first_not_of("0123456789") == std::string::npos;
  const auto target = digits && key && *key ? ParseTarget(std::getenv("NHL_RINK_FEED"), key, game) : std::nullopt;
  if (!target) {
    REXLOG_WARN("[rink-feed] off: needs NHL_RINK_FEED (a URL), NHL_RINK_FEED_KEY and NHL_OBSERVER_TOKEN");
    return;
  }
  const char* scale_env = std::getenv("NHL_RINK_FEED_SCALE");
  const float scale = scale_env && *scale_env ? float(std::atof(scale_env)) : 1.0f;
  REXLOG_INFO("[rink-feed] game {}: sampling at {} Hz (scale {})", game, kHz, scale);
  std::string samples;
  int count = 0;
  uint32_t first_tick = 0;
  auto next = std::chrono::steady_clock::now();
  for (;;) {
    next += std::chrono::milliseconds(1000 / kHz);
    std::this_thread::sleep_until(next);
    const std::string s = Sample(base, scale);
    if (!s.empty()) {
      if (!count) first_tick = U32(base, kAD + 0xA8).value_or(0);
      samples += (count ? "," : "") + s;
      ++count;
    }
    if (count < kHz) {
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
      const int status = Post(t, body);
      // A log line for the first failure and every 60th after, not one a second.
      if (status != 200 && g_failures++ % 60 == 0) REXLOG_WARN("[rink-feed] post answered {}", status);
      --g_in_flight;
    }).detach();
  }
}

// Starts with the process when NHL_RINK_FEED is set (no hook: nothing else changes).
[[maybe_unused]] const bool g_started = [] {
  const char* feed = std::getenv("NHL_RINK_FEED");
  if (!feed || !*feed) return false;
  std::thread(Run).detach();
  return true;
}();

}  // namespace
