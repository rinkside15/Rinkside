// The website's Watch button (docs/spectating.md, contract C10): a signed-in player presses
// Watch on a live game, and this game, if it is open and online, joins that game as a
// spectator by the in-game path (contract C8, nhl::observer::RequestSpectate from C9).
//
// While online with an account (NHL_ONLINE, NHL_ACCOUNT_TOKEN and NHL_MATCH_SERVER, as
// src/account.h), a worker thread asks the match server every 3 s for a pending request
// (GET /api/spectate/pending; the poll also tells the server this game is open), hands one to
// RequestSpectate, and acks the outcome: joined, busy, not_online or failed. An observer copy
// started with NHL_OBSERVER=1 (the rig, the rink feed) never polls.
//
// HYPOTHESIS: RequestSpectate may be called from any thread (C9 says "Any thread" for its
// API) and returns at once; Started means the join began, which is acked as "joined".

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>

#include <rex/logging.h>

#include "src/account.h"
#include "src/online/online.h"

// C9's RequestSpectate comes with src/online/observer.h on exp/observer-game. Until that branch
// is merged here, this declares it per contract C10 and answers Failed, so this file builds on
// its own. MERGE: once observer.h (with RequestSpectate) is in, the #else part goes unused.
#if __has_include("src/online/observer.h")
#include "src/online/observer.h"
#else
namespace nhl::observer {
enum class SpectateRequest { Started, Busy, NotOnline, Failed };
SpectateRequest RequestSpectate(uint64_t) { return SpectateRequest::Failed; }
}  // namespace nhl::observer
#endif

namespace {

constexpr auto kPollEvery = std::chrono::seconds(3);

const char* Result(nhl::observer::SpectateRequest r) {
  using R = nhl::observer::SpectateRequest;
  switch (r) {
    case R::Started: return "joined";
    case R::Busy: return "busy";
    case R::NotOnline: return "not_online";
    default: return "failed";
  }
}

void Run() {
  // Let the runtime and the log start first.
  std::this_thread::sleep_for(std::chrono::seconds(10));
  if (!nhl::online::Enabled() || !nhl::account::Available()) return;
  REXLOG_INFO("[spectate-remote] polling for the website's Watch every 3 s");
  for (;; std::this_thread::sleep_for(kPollEvery)) {
    const auto ask = nhl::account::TakeSpectateRequest();
    if (!ask) continue;
    const char* result = Result(nhl::observer::RequestSpectate(ask->game_id));
    REXLOG_INFO("[spectate-remote] watch game {} ({}): {}", ask->game_id, ask->mode, result);
    if (!nhl::account::AckSpectate(ask->id, result)) REXLOG_WARN("[spectate-remote] ack not delivered");
  }
}

[[maybe_unused]] const bool g_started = [] {
  // Only environment reads here: other files' statics may not be built yet.
  const char* online = std::getenv("NHL_ONLINE");
  const char* observer = std::getenv("NHL_OBSERVER");
  if (!online || *online != '1' || (observer && *observer == '1')) return false;
  std::thread(Run).detach();
  return true;
}();

}  // namespace
