// EASHL player level badge: the emblem with the player's level (1..100, the Blaze server's
// EashlStats.Level, sent with the Team Play line: online/client/profile/name_tags.h OtpLine::level) that sits on the
// right of the scorer card (online/client/ui/nhl_scorer_banner.cpp) and in the F1 menu's Profile tab.
//
// The emblem is a chamfered shield with a faceoff circle in it, drawn with ImGui, so it is sharp at
// any size. Its metal changes every 20 levels and it gains a piece with each tier:
//   1-19  Bronze    plain shield
//   20-39 Silver    + side wings
//   40-59 Gold      + a peak on top
//   60-79 Platinum  + crossed sticks behind
//   80-99 Diamond   + ice facets and a glint running round the rim
//   100   Legend    black and gold, a crown, an orange glow
// Four pips under the number show how far into its tier the level is (one per 5 levels).
//
//   NHL_LEVEL_BADGE_SHEET=1   the overlay draws every tier's badge in a grid (previews, screenshots)
#pragma once

#include <cstdint>

#include <imgui.h>

namespace nhl::ui::level_badge {

inline constexpr int kMaxLevel = 100;

struct Tier {
  const char* name;
  int first, last;                  // the levels in it
  uint32_t light, mid, dark;        // the metal, 0xRRGGBB
  uint32_t field_top, field_bottom;  // the shield's inside
  uint32_t number;                  // the level's colour
};

// The tier of a level (clamped to 1..100).
const Tier& TierOf(int level);

// Draws the badge centred on `centre`; `r` is half the shield's height (wings, peak and crown reach
// beyond it: Extent). level < 1: unknown, a bronze shield with a dash. `t` animates the glints.
void Draw(ImDrawList* draw, ImFont* font, ImVec2 centre, float r, int level, float alpha, double t);

// How far the badge reaches from its centre, in units of r: left/right (wings) and up (peak, crown).
struct Extent {
  float side, up;
};
Extent ExtentOf(int level);

// NHL_LEVEL_BADGE_SHEET=1: every tier's badge in a grid over the screen (called by the overlay).
bool SheetEnabled();
void DrawSheet(ImDrawList* draw, ImFont* font, ImVec2 display, double t);

}  // namespace nhl::ui::level_badge
