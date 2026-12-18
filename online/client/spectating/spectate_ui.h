// Spectating in the game's own menus (documentation/online/spectate-ui.md): the host end of the patched
// front-end movies (online/client/spectating/spectate_ui_assets.inc).
//
// The movies load fe/ion/game/rinkside/rsstate.big every second (scorebug in an online
// match, the online zone in the menus); it is served here, built for the current state
// of the spectator API (contract C9, online/client/spectating/observer.h). The spectator pause menu loads
// rscmd_<name>.big to ask for a camera preset (cam0..cam2), the next or previous followed
// player (next, prev) or to leave (leave); the open is the command.
#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace nhl::spectate_ui {

// Called for every guest open of a loose asset (shared/filesystem/loose_tree_device.cpp). The bytes to
// serve instead of the file, or nullptr to serve the file.
std::shared_ptr<const std::vector<uint8_t>> ServeAsset(std::string_view path);

// True while the match scorebug (overlay_0) is loaded and polling rshud.big: it shows the
// update notice in its own drop-down message, so the overlay card need not.
bool HudShowsNotices();

}  // namespace nhl::spectate_ui
