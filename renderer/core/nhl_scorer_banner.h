// EASHL scorer banner overlay: draws src/scorer_banner.h's latest banner at the
// bottom centre in the rank-up card's style (renderer/core/nhl_rating_card.cpp): the scorer's picture,
// "SCORED BY", only their gamertag, and their career goals / assists / points / games.
// Slides up, holds a few seconds, fades; never takes input.
#pragma once

#include <cstdint>
#include <optional>

#include <imgui.h>

#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>

#include "src/scorer_banner.h"

namespace nhl::ui {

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
};

}  // namespace nhl::ui
