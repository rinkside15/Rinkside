// The front-end movies for spectating (src/spectate_ui_assets.inc, docs/spectate-ui.md),
// built with src/branding_assets.cpp's Apt machinery.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace nhl::branding {

// What fe/ion/game/rinkside/rsstate.big tells the menus (_global.rsSpec).
struct SpectateState {
  bool on = false, catching = false, pending = false, failed = false;
  int watchers = 0, camera = 0;
  bool operator==(const SpectateState &) const = default;
};

// Writes the patched game browser, scorebugs, pause menus and online zone, and the
// rinkside/ state and command movies, into the generated overlay (from PrepareAssets).
void PrepareSpectateAssets(const std::filesystem::path &compiled_root,
                           const std::filesystem::path &writable_cache);

// rsstate.big for `state`; nullptr before PrepareSpectateAssets has run or when it failed.
std::shared_ptr<const std::vector<uint8_t>> SpectateStateMovie(const SpectateState &state);

}  // namespace nhl::branding
