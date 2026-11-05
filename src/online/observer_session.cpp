// Observer on/off switch (contract C8) and the front end's spectator API (contract C9).
//
// Two ways in:
// - NHL_OBSERVER=1 at start-up (the launcher and website path): on from the start, the stream
//   starts at once from NHL_OBSERVER_TOKEN / NHL_OBSERVER_STREAM, observer_walk.cpp walks the
//   menus, and the first game joined is the observer's.
// - In a game already running: a player joins a live relay game that allows spectators; Blaze
//   sends a spectator-only NotifyGameSetup whose game attributes carry RSOBS (the stream token),
//   RSREL (the relay stream address), RSDLY and RSMODE. The network pump hook
//   (src/chat_hooks.cpp -> src/online/match_rules.cpp) hands over the current game every pump;
//   the first pump that shows RSOBS turns the role on. HYPOTHESIS: the game is in the SDK
//   GameManager's registry from the pump that handles NotifyGameSetup, ahead of the online
//   setup's comm creation (setup state 0, sub_83214580). No walk: the user is in the menus.
// Either way, leaving that game (the registry shows none, or another one) turns the role off:
// the stream closes, the clock goes back to x1, role and camera state reset (the feeder resets
// at the next StartMatch anyway) and every hook calls through again.
//
// RequestLeave uses paths the game already has, on this copy only (nothing it does is sent):
// - in the match, the feeder pushes one record that drops every player, so the stock drop
//   handler (sub_83146CE8 -> sub_831423E0) finds no humans left, ends the match (QM+0x40,
//   comm shut) and the game leaves as when every opponent disconnects;
// - before the match, setup stops waiting (the observer's setup window closes), so the stock
//   timeouts fail setup (state 9) and the game leaves by its stock failed-setup path.
// HYPOTHESIS for both: that end-of-match and failed-setup flows take this copy out of the
// Blaze game (a RemovePlayer of itself, which C8 allows) and back to the menus. The native under
// Apt's _LeaveSession would be the direct way; its address was not found statically.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include <rex/logging.h>

#include "src/online/observer.h"

namespace {

constexpr int kTicksPerSecond = 30;  // relay ticks (records) per second

const bool g_env = [] {
  const char* v = std::getenv("NHL_OBSERVER");
  return v && std::strcmp(v, "1") == 0;
}();

std::atomic<bool> g_active{g_env};
std::atomic<bool> g_leave{false};
std::atomic<int> g_delay{-1}, g_watchers{0};
std::atomic<uint32_t> g_behind{0};
std::mutex g_mutex;
nhl::observer::SpectateSession g_session{g_env};

// The stream should be up before this copy's DirtySDK link reaches the relay, which admits
// it only after the hello.
const bool g_stream = [] {
  if (!g_env) return false;
  const char* token = std::getenv("NHL_OBSERVER_TOKEN");
  const char* relay = std::getenv("NHL_OBSERVER_STREAM");
  nhl::observer::StartStream(token ? token : "", relay ? relay : "", true);
  return true;
}();

int Number(const std::string& s, int none) { return s.empty() ? none : std::atoi(s.c_str()); }

// Off for this game; the caller holds g_mutex.
void TurnOff(const char* why) {
  g_session.Stopped();
  if (!g_active.exchange(false)) return;
  REXLOG_WARN("[observer] off: {}", why);
  nhl::observer::StopStream();
  nhl::observer::NormalSpeed();
  nhl::observer::ResetCamera();
  g_behind.store(0);
}

}  // namespace

namespace nhl::observer {

bool On() { return g_active.load(std::memory_order_relaxed); }

void Abort(const char* why) {
  std::lock_guard lock(g_mutex);
  TurnOff(why);
}

void OnGame(uint32_t game, const std::function<std::string(const char*)>& attribute) {
  g_watchers.store(game ? Number(attribute("RSWCH"), 0) : 0, std::memory_order_relaxed);
  std::lock_guard lock(g_mutex);
  const std::string token = game ? attribute("RSOBS") : "";
  switch (g_session.Update(game, !token.empty())) {
    case SpectateSession::kStart: {
      const std::string relay = attribute("RSREL"), mode = attribute("RSMODE");
      if (relay.empty()) {
        REXLOG_ERROR("[observer] game {:08X} has RSOBS but no RSREL: not spectating", game);
        g_session.Stopped();
        return;
      }
      ResetRole();
      g_leave.store(false);
      g_delay.store(Number(attribute("RSDLY"), -1));
      g_active.store(true);
      StartStream(token, relay, false);
      REXLOG_INFO("[observer] spectating game {:08X} ({}, delay {} s), stream {}", game, mode.empty() ? "?" : mode,
                  g_delay.load(), relay);
      break;
    }
    case SpectateSession::kStop:
      TurnOff("left the game");
      g_leave.store(false);
      g_delay.store(-1);
      break;
    case SpectateSession::kNothing:
      break;
  }
}

bool LeaveRequested() { return g_leave.load(std::memory_order_relaxed); }

void NoteBehind(uint32_t ticks) { g_behind.store(ticks, std::memory_order_relaxed); }

// C9.
bool Active() { return On(); }
int SecondsBehindLive() { return On() ? int(g_behind.load(std::memory_order_relaxed) / kTicksPerSecond) : 0; }
int DelaySeconds() { return On() ? g_delay.load(std::memory_order_relaxed) : -1; }
int WatchersOnThisGame() { return g_watchers.load(std::memory_order_relaxed); }
const char* LiveGamesHint() { return nullptr; }

void RequestLeave() {
  if (!On() || g_leave.exchange(true)) return;
  REXLOG_INFO("[observer] leave requested");
  NormalSpeed();
}

}  // namespace nhl::observer
