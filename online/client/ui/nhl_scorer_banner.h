// EASHL scorer card overlay: draws online/client/match/scorer_banner.h's latest goal as a broadcast-style
// card right above the scorer (followed through the game's indicator table): a yellow "GOAL"
// tab with which goal this game it is, the scorer's picture, gamertag, career line and goals.
// Pops up, holds a few seconds, fades; never takes input.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <imgui.h>

#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>

#include "online/client/match/scorer_banner.h"

namespace nhl::ui {

// The card's size at scale 1 (1080p): the body is 74 high, the GOAL tab 22 above it, the pointer 9 below.
inline constexpr float kScorerCardWidth = 470, kScorerCardHeight = 96;

// Draws a scorer card for `b` with its top-left at `top_left`, scale `s` (1 = 1080p), fade `alpha`,
// `t` seconds into its life (animated backgrounds), the pointer under it aimed at `pointer_x`. Used by the
// goal overlay below and the F1 menu's Profile preview.
void DrawScorerCard(ImDrawList* draw, rex::ui::ImGuiDrawer* drawer, const nhl::scorer_banner::Banner& b,
                    const std::string& background, ImVec2 top_left, float s, float alpha, float t, float pointer_x);

class NhlScorerBanner : public rex::ui::ImGuiDialog {
 public:
  explicit NhlScorerBanner(rex::ui::ImGuiDrawer* drawer);

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  rex::ui::ImGuiDrawer* drawer_;
  std::optional<nhl::scorer_banner::Banner> shown_;
  uint64_t seen_serial_ = 0;
  double shown_at_ = 0;
  double cut_at_ = -1;     // card time of the last camera cut (b.cuts), -1 none
  uint32_t cuts_seen_ = 0;
  float visible_ = 1.0f;    // fades to 0 while the scorer is out of the shot
  ImVec2 last_off_{};       // where he was, out of the shot (for the log)
  ImVec2 anchor_{};          // the scorer's point on screen, followed smoothly
  bool have_anchor_ = false;
  bool logged_ = false;      // its place was logged
  std::string background_;   // its background id (online/client/ui/nhl_scorer_backgrounds.h)
  size_t cycle_ = 0;         // NHL_SCORER_BANNER_BG=cycle: the next background
  // A secret background just unlocked (online/client/profile/konami.h): its reveal card, from reveal_at_.
  uint32_t secret_seen_ = 0;
  double reveal_at_ = -1;
  std::string reveal_id_, reveal_error_;
  void DrawSecretReveal(ImGuiIO& io);
};

}  // namespace nhl::ui
