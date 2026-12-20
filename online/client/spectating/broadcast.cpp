// A lease permits only the structured motion samples in rink_feed.cpp.
#include "online/client/spectating/broadcast.h"
#include "online/client/spectating/rink_feed.h"
#include "online/client/network/online.h"
#include "online/client/profile/account.h"
#include "shared/renderer/core/nhl_settings.h"
#include "shared/renderer/core/present_stats.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <fmt/format.h>

namespace nhl::broadcast {
namespace {
using namespace std::chrono_literals;
constexpr char kSetting[] = "share_rink_motion";
std::atomic<uint64_t> game{0};
std::atomic<bool> sending{false};
std::mutex control;
uint64_t generation = 0;

std::atomic<bool>& Preference() {
  static std::atomic<bool> enabled{nhl::LoadBool(kSetting, false)};
  return enabled;
}

void Stop() {
  if (sending.exchange(false)) rink_feed::SetTarget(0, "");
}

void Run() {
  using namespace nhl::present_stats;
  uint64_t last = 0;
  float baseline = 0;
  int baseline_ping = -1;
  int strikes = 0;
  for (;;) {
    std::this_thread::sleep_for(1s);
    const uint64_t id = game.load();
    if (!id || !Enabled()) continue;
    if (!account::Available()) {
      Stop();
      continue;
    }
    uint64_t version;
    {
      std::lock_guard lock(control);
      if (id != game.load() || !Enabled()) continue;
      version = generation;
    }
    const auto window = windows.load(std::memory_order_acquire);
    const float rate = window == last ? 0.0f : fps.load();
    last = window;
    const float longest = slowest_ms.load();
    const int ping = online::ServerPingMs();
    if (!sending.load()) {
      baseline = rate;
      baseline_ping = ping;
      strikes = 0;
    }
    const bool slower = rate < baseline * 0.90f || longest > 100 ||
                        (baseline_ping >= 0 && ping > baseline_ping + 50);
    strikes = slower ? strikes + 1 : 0;
    const bool degraded = strikes >= 2 || rate < 40 || longest > 150 || ping > 250;
    if (degraded) Stop();
    const auto body = fmt::format(
        R"({{"gameId":"{}","fps":{:.1f},"slowestMs":{:.1f},"pingMs":{},"degraded":{}}})",
        id, rate, longest, ping, degraded);
    account::BroadcastJob job;
    const int status = account::ReportBroadcast(body, &job);
    {
      std::lock_guard lock(control);
      // A slow HTTP response cannot restore sharing after leaving or opting out.
      if (version != generation) continue;
      if (!degraded && status == 200 && !job.rink_key.empty()) {
        rink_feed::SetTarget(id, job.rink_key);
        sending.store(true);
      } else {
        Stop();
      }
    }
    std::this_thread::sleep_for(status == 404 ? 9s : 1s);
  }
}
}  // namespace

void SetGame(uint64_t id) {
  if (game.load() == id) return;
  std::lock_guard lock(control);
  ++generation;
  game.store(id);
  Stop();
  static std::once_flag start;
  if (id && !std::getenv("NHL_OBSERVER") && !std::getenv("NHL_RINK_FEED")) {
    std::call_once(start, [] { std::thread(Run).detach(); });
  }
}

bool Enabled() { return Preference().load(); }

void SetEnabled(bool on) {
  {
    std::lock_guard lock(control);
    ++generation;
    Preference().store(on);
    if (!on) Stop();
  }
  nhl::SaveSetting(kSetting, on ? "1" : "0");
}

bool Streaming() { return sending.load(); }
}  // namespace nhl::broadcast
