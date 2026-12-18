// Post-game rating summary: after a ranked game is counted, a card slides in at
// the top of the screen with the rank icon, the new rating and its change, and
// the progress to the next rank (a promotion gets the new rank's glow). It hides
// itself after a few seconds and never takes input.
//
// The result comes from the match server (online/client/profile/name_tags.h LastRanked), polled
// every few seconds while in an online game and for a while after it; only a
// game counted after the game started shows a card.
//
//   NHL_RATING_CARD_TEST=1   show the latest counted game right away (preview)
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <imgui.h>

#include <rex/ui/imgui_dialog.h>

#include "online/client/profile/name_tags.h"

struct ImFontAtlas;

namespace nhl::ui {

// A PNG from the exe's resources (shared/assets/branding/branding.rc.in), scaled to
// size x size straight RGBA; empty if missing. COM must be initialized.
std::vector<uint8_t> DecodePngResource(int resource, int size);

// A rank's icon (0 Rookie .. 4 Hall of Fame) from the UI atlas, once AddIcons ran.
void DrawRankIcon(ImDrawList* draw, int rank, ImVec2 center, float size, float alpha = 1.0f);

class NhlRatingCard : public rex::ui::ImGuiDialog {
 public:
  explicit NhlRatingCard(rex::ui::ImGuiDrawer* drawer);
  ~NhlRatingCard();

  // From the app's OnConfigureFonts, after every font: puts the rank icons in
  // the ImGui atlas (they upload with it) and builds the atlas.
  static void AddIcons(ImFontAtlas* atlas);

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  // Shared with the poller, which is not waited for: it may be in a request of up
  // to 6 s, and finishes it after the card is gone.
  struct Shared {
    std::atomic<bool> stop{false};
    std::mutex mutex;
    std::optional<nhl::name_tags::RankedResult> pending;  // set by the poller
  };
  static void Poll(std::shared_ptr<Shared> shared);

  std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
  std::optional<nhl::name_tags::RankedResult> shown_;
  double shown_at_ = 0;
};

}  // namespace nhl::ui
