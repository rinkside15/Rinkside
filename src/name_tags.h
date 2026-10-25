#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Gamertag tag styles (rank or role colors) from the match server, for the
// in-game player indicators. Lookups never block: an unknown gamertag returns
// nothing and is fetched on a worker thread; later frames pick up the result.
//
//   NHL_MATCH_SERVER=<url>      match server base URL (the launcher passes its
//                               configured server); default https://<NHL_ONLINE_SERVER>
//   NHL_NAME_TAG_TEST=<rrggbb>[,<rrggbb>]
//                               style every indicator label with this color and
//                               optional glow (offline check of the rendering)
namespace nhl::name_tags {
struct Style {
  uint32_t color = 0xFFFFFF;           // 0xRRGGBB
  std::optional<uint32_t> glow;        // 0xRRGGBB
};
// Online indicators: the server's tag for this gamertag, once fetched.
std::optional<Style> ForGamertag(std::string_view gamertag);
// NHL_NAME_TAG_TEST, applied to every label (gamertags and player names).
std::optional<Style> TestStyle();
// Blocking (2 s timeout): a line about the player's ranked game of the past week
// for the main-menu notification panel - a promotion, or the rating change.
std::optional<std::string> LastRankedMessage(const std::string &username);
}  // namespace nhl::name_tags
