#pragma once
// PlayStation button icons: with a PlayStation controller connected, the menus' button icons
// (fe/ion/external/ion_sports07/platform/proxy/art/*.big) are served as PlayStation ones
// (shared/frontend/branding_assets.cpp PlayStationButton); with any other controller, or none, the game's
// own Xbox 360 icons stay. NHL_BUTTON_ICONS=playstation / xbox forces one or the other.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

namespace nhl::ps_buttons {

// A PlayStation controller (DualShock 3/4, DualSense) is connected (a Sony HID game controller).
bool PlayStationPad();

// The bytes to serve for the game file at `path` (the loose tree's path, backslashes) whose
// copy on disk is `host`, or nullptr to serve it as it is.
std::shared_ptr<const std::vector<uint8_t>> Serve(std::string_view path, const std::filesystem::path &host);

}  // namespace nhl::ps_buttons
