// EASHL post-match level card (online/client/profile/level_card.h): an opaque backdrop over the game's own progress
// screen, the level badge (online/client/ui/nhl_level_badge.h), the match's XP in parts and the bar
// moving to the new total, LEVEL UP when it crosses one. Drawn from the scorer banner's dialog.
#pragma once

#include <imgui.h>

namespace nhl::ui {

// Draws the post-match level card when online/client/profile/level_card.h has one.
void DrawLevelCard(ImGuiIO& io);

}  // namespace nhl::ui
