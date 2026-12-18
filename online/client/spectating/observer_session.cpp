// Observer on/off switch (contract C8) and the front end's spectator API (contract C9).
//
// Two ways in:
// - NHL_OBSERVER=1 at start-up (the launcher and website path): on from the start, the stream
//   starts at once from NHL_OBSERVER_TOKEN / NHL_OBSERVER_STREAM, observer_walk.cpp walks the
//   menus, and the first game joined is the observer's.
// - In a game already running: a player joins a live relay game that allows spectators; Blaze
//   sends a spectator-only NotifyGameSetup whose game attributes carry RSOBS (the stream token),
//   RSREL (the relay stream address), RSDLY and RSMODE. The network pump hook
//   (online/client/social/chat_hooks.cpp -> online/client/match/match_rules.cpp) hands over the current game every pump;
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
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include <rex/logging.h>

#include "shared/performance/frame_pacing.h"
#include "online/client/spectating/observer.h"
#include "online/client/network/online.h"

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
std::string g_mode = [] {  // under g_mutex
  const char* v = g_env ? std::getenv("NHL_OBSERVER_MODE") : nullptr;
  return std::string(v ? v : "");
}();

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

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Remote spectate (RequestSpectate).
constexpr int64_t kPumpFreshMs = 5000;      // the Blaze pump ran this recently: signed in
constexpr int64_t kPendingLimitMs = 60000;  // a join that shows nothing by then failed
std::atomic<uint32_t> g_game{0};            // the pump's current Blaze game
std::atomic<int64_t> g_pump_ms{INT64_MIN / 2};
std::atomic<bool> g_pending{false};
std::atomic<int64_t> g_pending_since{0};
std::atomic<bool> g_go{false};  // the joined game's RSGO
std::atomic<uint16_t> g_relay_port{0};  // the current game's RSREL port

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
  const bool go = game && attribute("RSGO") == "1";
  if (g_go.exchange(go, std::memory_order_relaxed) != go) REXLOG_INFO("[observer] RSGO {}", go);
  const std::string rel = game ? attribute("RSREL") : "";
  const size_t colon = rel.rfind(':');
  const uint16_t port = colon == std::string::npos ? 0 : uint16_t(std::atoi(rel.c_str() + colon + 1));
  if (g_relay_port.exchange(port, std::memory_order_relaxed) != port) REXLOG_INFO("[observer] relay port {}", port);
  g_game.store(game, std::memory_order_relaxed);
  g_pump_ms.store(NowMs(), std::memory_order_relaxed);
  std::lock_guard lock(g_mutex);
  const std::string token = game ? attribute("RSOBS") : "";
  if (game && g_pending.load()) {
    g_pending.store(false);
    REXLOG_INFO("[observer] remote spectate: game {:08X} joined {}", game,
                token.empty() ? "as a player's game without RSOBS: not spectating" : "to spectate");
  }
  switch (g_session.Update(game, !token.empty())) {
    case SpectateSession::kStart: {
      const std::string relay = attribute("RSREL"), mode = attribute("RSMODE");
      if (relay.empty()) {
        REXLOG_ERROR("[observer] game {:08X} has RSOBS but no RSREL: not spectating", game);
        g_session.Stopped();
        return;
      }
      ResetRole();
      g_mode = mode;
      g_leave.store(false);
      g_delay.store(Number(attribute("RSDLY"), -1));
      g_active.store(true);
      // RSREL's port at the address this copy's game reaches the relay on (XNetServerToInAddr:
      // the Blaze server's), as its DirtySDK link and players' checkpoints do. RSREL names the
      // provider's own address, which a copy on the provider's network may not reach (watch-3).
      const uint32_t server = nhl::online::ServerAddr();  // network order
      const uint8_t* ip = reinterpret_cast<const uint8_t*>(&server);
      const std::string stream = server ? std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." +
                                              std::to_string(ip[2]) + "." + std::to_string(ip[3]) + ":" +
                                              std::to_string(RelayPort())
                                        : relay;
      StartStream(token, stream, false);
      REXLOG_INFO("[observer] spectating game {:08X} ({}, delay {} s), stream {}", game, mode.empty() ? "?" : mode,
                  g_delay.load(), stream);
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

std::string Mode() {
  std::lock_guard lock(g_mutex);
  return g_mode;
}

bool LeaveRequested() { return g_leave.load(std::memory_order_relaxed); }

void NoteBehind(uint32_t ticks) { g_behind.store(ticks, std::memory_order_relaxed); }

// C9.
bool Active() { return On(); }
int SecondsBehindLive() { return On() ? int(g_behind.load(std::memory_order_relaxed) / kTicksPerSecond) : 0; }
int DelaySeconds() { return On() ? g_delay.load(std::memory_order_relaxed) : -1; }
int WatchersOnThisGame() { return g_watchers.load(std::memory_order_relaxed); }
const char* LiveGamesHint() { return nullptr; }

SpectateRequest RequestSpectate(uint64_t gameId) {
  if (!nhl::online::Enabled() || NowMs() - g_pump_ms.load() > kPumpFreshMs) return SpectateRequest::NotOnline;
  if (On() || g_game.load() || nhl::frame_pacing::InGameplay() || g_pending.load()) return SpectateRequest::Busy;
  if (gameId == 0 || gameId > 0xFFFFFFFFull) return SpectateRequest::Failed;  // Blaze 3 game ids are 32-bit
  g_pending_since.store(NowMs());
  g_pending.store(true);
  nhl::online::AcceptGameInvite(uint32_t(gameId));
  return SpectateRequest::Started;
}

bool GoToMatch() { return On() && g_go.load(std::memory_order_relaxed); }

uint16_t RelayPort() { return g_relay_port.load(std::memory_order_relaxed); }

bool RemoteSpectatePending() {
  if (!g_pending.load()) return false;
  if (NowMs() - g_pending_since.load() <= kPendingLimitMs) return true;
  if (g_pending.exchange(false)) REXLOG_WARN("[observer] remote spectate: no game joined in 60 s");
  return false;
}

void RequestLeave() {
  if (!On() || g_leave.exchange(true)) return;
  REXLOG_INFO("[observer] leave requested");
  NormalSpeed();
}

}  // namespace nhl::observer
