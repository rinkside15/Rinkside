// Who an online match is waiting for (see waiting_players.h).
#include "online/client/match/waiting_players.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/types.h>

namespace nhl::waiting {
namespace {

constexpr uint32_t kGameData = 0x83BFE99C;   // u32: gd (+0x68 + 4 x team: lineup)
constexpr uint32_t kLocalSlot = 0x83D18BF1;  // u8: this copy's input slot
constexpr uint32_t kEntry = 48, kEntries = 6, kCpu = 0xFFFFFFFFu;
constexpr uint32_t kSlots = 12;
// A cutscene list shows once the wait has lasted this long: the game often ends a stoppage's
// presentation for everyone at once, and those visits would only flash names.
constexpr auto kSkipDelay = std::chrono::milliseconds(750);
// No report for this long: the wait is over (the hook stopped asking).
constexpr auto kStale = std::chrono::milliseconds(250);

using Clock = std::chrono::steady_clock;

bool Enabled() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_WAITING_PLAYERS");
    return !v || *v != '0';
  }();
  return on;
}

std::mutex g_mutex;
Kind g_kind = Kind::kNone;
Clock::time_point g_since, g_last;
std::vector<Name> g_names;
uint32_t g_logged_mask = 0;
Kind g_logged_kind = Kind::kNone;

std::string ReadName(uint8_t* base, uint32_t at) {
  std::string s;
  for (uint32_t i = 0; i < 24; ++i) {
    const char c = char(REX_LOAD_U8(at + i));
    if (!c) break;
    s += c;
  }
  return s;
}

// Slot -> gamertag from both teams' lineups.
std::array<std::string, kSlots> SlotNames(uint8_t* base) {
  std::array<std::string, kSlots> out;
  const uint32_t gd = REX_LOAD_U32(kGameData);
  if (!gd) return out;
  const uint32_t local = REX_LOAD_U8(kLocalSlot);
  for (uint32_t team = 0; team < 2; ++team) {
    const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * team);
    if (!lineup) continue;
    for (uint32_t e = 0; e < kEntries; ++e) {
      const uint32_t at = lineup + e * kEntry;
      const uint32_t owner = REX_LOAD_U32(at);
      if (owner == kCpu) continue;
      const uint32_t slot = owner == 0 ? local : (owner >> 8) - 1;
      if (slot >= kSlots || !out[slot].empty()) continue;
      out[slot] = ReadName(base, at + 4);
    }
  }
  return out;
}

const char* KindName(Kind k) { return k == Kind::kSkip ? "skip" : k == Kind::kResume ? "resume" : "none"; }

}  // namespace

void Report(uint8_t* base, Kind kind, uint32_t waiting, uint32_t valid) {
  if (!Enabled()) return;
  waiting &= valid & ((1u << kSlots) - 1);
  if (!waiting) {
    Clear(kind);
    return;
  }
  const auto now = Clock::now();
  const uint32_t local = REX_LOAD_U8(kLocalSlot);
  std::lock_guard lock(g_mutex);
  if (g_kind != kind || now - g_last > kStale) g_since = now;
  g_kind = kind;
  g_last = now;
  if (kind == g_logged_kind && waiting == g_logged_mask) return;  // same names as last time
  const auto names = SlotNames(base);
  g_names.clear();
  std::string line;
  for (uint32_t i = 0; i < kSlots; ++i) {
    if (!(waiting & (1u << i))) continue;
    Name n{names[i].empty() ? fmt::format("Player {}", i + 1) : names[i], i == local};
    line += fmt::format(" {}={}", i, n.gamertag);
    g_names.push_back(std::move(n));
  }
  g_logged_kind = kind;
  g_logged_mask = waiting;
  REXLOG_INFO("[waiting] {}: waiting for{} (slots {:03X} of {:03X})", KindName(kind), line, waiting, valid);
}

void Clear(Kind kind) {
  std::lock_guard lock(g_mutex);
  if (g_kind != kind && g_logged_kind != kind) return;
  if (g_logged_kind == kind) REXLOG_INFO("[waiting] {}: nobody left", KindName(kind));
  g_kind = g_logged_kind = Kind::kNone;
  g_logged_mask = 0;
  g_names.clear();
}

State Get() {
  State s;
  std::lock_guard lock(g_mutex);
  const auto now = Clock::now();
  if (g_kind == Kind::kNone || now - g_last > kStale) return s;
  if (g_kind == Kind::kSkip && now - g_since < kSkipDelay) return s;
  s.kind = g_kind;
  s.names = g_names;
  return s;
}

}  // namespace nhl::waiting
