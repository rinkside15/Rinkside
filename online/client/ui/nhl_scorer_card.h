// The EASHL scorer card itself: a gold GOAL plate with which goal of the game it is, then the scorer's picture, gamertag,
// career line and level badge over their card background, in a metal frame. Drawn over the scorer by nhl_scorer_banner.cpp,
// in the F1 menu's Profile tab, and without the game by tools/content/card_previews (`card_previews.py goal`).
#pragma once

#include <string>

#include <imgui.h>

#include "online/client/match/scorer_banner.h"

namespace rex::ui {
class ImGuiDrawer;
}

namespace nhl::ui {

// The card's size at scale 1 (1080p): the GOAL plate is 22 high, the body 74 below it, the pointer 9 under that.
// tools/e2e/scorer_banner_test.ps1 finds the plate by its gold (F5C518) at the card's top left.
inline constexpr float kScorerCardWidth = 470, kScorerCardHeight = 96, kScorerTabHeight = 22;

// Draws a scorer card for `b` with its top-left at `top_left`, scale `s` (1 = 1080p), fade `alpha`, `t` seconds into its
// life (it opens over the first half second), the pointer under it aimed at `pointer_x`.
void DrawScorerCard(ImDrawList* draw, rex::ui::ImGuiDrawer* drawer, const nhl::scorer_banner::Banner& b,
                    const std::string& background, ImVec2 top_left, float s, float alpha, float t, float pointer_x);

}  // namespace nhl::ui
