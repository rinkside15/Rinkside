// nhl-legacy-builder - works out what the player picked as the game input, so a wrong
// pick gets a plain message (a folder, the PC install, an archive, a PS3 dump, another
// game, a title-updated dump...) instead of "not a recognized image". When the intent is
// clear the input is redirected instead: a folder with exactly one disc image in it, a
// default.xex (its folder), or a folder holding the extracted game one level down.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "errors.h"

namespace packager {

// NHL Legacy Edition's Xbox 360 title ID (XEX execution info).
constexpr uint32_t kNhlLegacyTitleId = 0x454109EC;

struct ResolvedInput {
  std::filesystem::path path;
  bool is_folder = false;
  std::string note;  // set when the input was redirected (printed for the player)
};

// Classifies the input (--iso or --from; either kind is accepted for both).
bool ResolveInput(const std::filesystem::path& input, ResolvedInput& out, Error& err);

// Why a file isn't an Xbox 360 disc image (called once the XDVDFS probe failed).
Error DiagnoseImage(const std::filesystem::path& file);

// Title ID and version from the start of a default.xex (its XEX2 headers).
struct XexIdentity {
  bool ok = false;
  uint32_t title_id = 0;
  uint32_t version = 0;
  uint32_t base_version = 0;
};
XexIdentity ReadXexIdentity(std::string_view head);

// Bytes of default.xex enough for ReadXexIdentity.
constexpr size_t kXexHeadBytes = 64 * 1024;

// A path as UTF-8 text (path::string() throws on characters outside the ANSI code page).
std::string PathText(const std::filesystem::path& p);

}  // namespace packager
