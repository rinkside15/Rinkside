// The front-end movies for spectating (online/client/spectating/spectate_ui_assets.inc, documentation/online/spectate-ui.md),
// built with shared/frontend/branding_assets.cpp's Apt machinery.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace nhl::branding {

// What fe/ion/game/rinkside/rsstate.big tells the menus (_global.rsSpec).
struct SpectateState {
  // go: load the match now (a spectator that joined it in progress skips the lobby screens).
  bool on = false, catching = false, pending = false, failed = false, go = false;
  int watchers = 0, camera = 0;
  // The update notice for the scorebug's drop-down message (title: text); notice_id grows
  // with each new text and is 0 while there is none.
  int notice_id = 0;
  std::string notice;
  // This player may start a forfeit vote now (online/client/match/forfeit.h): the pause menus show Forfeit.
  bool forfeit = false;
  bool operator==(const SpectateState &) const = default;
};

// Writes the patched game browser, scorebugs, pause menus and online zone, and the
// rinkside/ state and command movies, into the generated overlay (from PrepareAssets).
void PrepareSpectateAssets(const std::filesystem::path &compiled_root,
                           const std::filesystem::path &writable_cache);

// rsstate.big for `state`; nullptr before PrepareAssets has run or when it failed.
std::shared_ptr<const std::vector<uint8_t>> SpectateStateMovie(const SpectateState &state);

}  // namespace nhl::branding
