// Host end of the spectating front end (src/spectate_ui.h, docs/spectate-ui.md).

#include "src/spectate_ui.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>

#include <rex/logging.h>

#include "src/online/observer.h"
#include "src/spectate_ui_assets.h"

namespace nhl::spectate_ui {
namespace {

std::mutex g_mutex;
bool g_was_pending = false;  // under g_mutex: the last state served had a Watch join pending
bool g_failed = false;       // under g_mutex: a Watch join ended without spectating, not yet shown
// The last state movie built, reused while the state stays the same (opens come every second).
nhl::branding::SpectateState g_last;
std::shared_ptr<const std::vector<uint8_t>> g_last_movie;

nhl::branding::SpectateState Current() {
  nhl::branding::SpectateState s;
  s.on = nhl::observer::Active();
  s.catching = s.on && nhl::observer::CatchingUp();
  s.camera = s.on ? nhl::observer::CameraPreset() : 0;
  // Players see their watchers; a spectator's own menu shows none.
  s.watchers = s.on ? 0 : std::max(0, nhl::observer::WatchersOnThisGame());
  s.pending = nhl::observer::RemoteSpectatePending();
  // A Watch join that stopped pending without spectating failed (60 s, or a game joined
  // without RSOBS): shown once.
  if (g_was_pending && !s.pending && !s.on) g_failed = true;
  g_was_pending = s.pending;
  s.failed = g_failed;
  g_failed = false;
  return s;
}

// "fe\ion\game\rinkside\rscmd_cam0.big" -> "cam0"; "" for other files.
std::string Command(const std::string &lower) {
  constexpr std::string_view kDir = "rinkside\\rscmd_", kExt = ".big";
  const size_t at = lower.find(kDir);
  if (at == std::string::npos || lower.size() < at + kDir.size() + kExt.size() ||
      lower.compare(lower.size() - kExt.size(), kExt.size(), kExt) != 0)
    return {};
  return lower.substr(at + kDir.size(), lower.size() - kExt.size() - at - kDir.size());
}

void Run(const std::string &command) {
  if (!nhl::observer::Active()) {
    REXLOG_WARN("[spectate-ui] {} ignored: not spectating", command);
    return;
  }
  REXLOG_INFO("[spectate-ui] {}", command);
  if (command == "cam0" || command == "cam1" || command == "cam2")
    nhl::observer::SetCameraPreset(command[3] - '0');
  else if (command == "next")
    nhl::observer::NextFollowPlayer(1);
  else if (command == "prev")
    nhl::observer::NextFollowPlayer(-1);
  else if (command == "leave")
    nhl::observer::RequestLeave();
}

}  // namespace

std::shared_ptr<const std::vector<uint8_t>> ServeAsset(std::string_view path) {
  if (path.size() < 20) return nullptr;
  std::string lower(path);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return char(c == '/' ? '\\' : std::tolower(c)); });
  if (lower.find("rinkside\\rs") == std::string::npos) return nullptr;
  if (lower.ends_with("rinkside\\rsstate.big")) {
    std::lock_guard lock(g_mutex);
    const auto state = Current();
    if (!g_last_movie || !(state == g_last)) {
      auto movie = nhl::branding::SpectateStateMovie(state);
      if (!movie) return nullptr;  // the file on disk: nothing on, nothing pending
      g_last = state;
      g_last_movie = std::move(movie);
    }
    return g_last_movie;
  }
  if (const std::string command = Command(lower); !command.empty()) Run(command);
  return nullptr;  // the inert movie on disk
}

}  // namespace nhl::spectate_ui
