// Post-game rating summary: after a ranked game is counted, a card slides in at
// the top of the screen with the rank icon, the new rating and its change, and
// the progress to the next rank (a promotion gets the new rank's glow). It hides
// itself after a few seconds and never takes input.
//
// The result comes from the match server (src/name_tags.h LastRanked), polled
// every few seconds while in an online game and for a while after it; only a
// game counted after the game started shows a card.
//
//   NHL_RATING_CARD_TEST=1   show the latest counted game right away (preview)
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <rex/ui/imgui_dialog.h>

#include "src/name_tags.h"

struct ImFontAtlas;

namespace nhl::ui {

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
  void Poll();

  std::thread poller_;
  std::atomic<bool> stop_{false};
  std::mutex mutex_;
  std::optional<nhl::name_tags::RankedResult> pending_;  // set by the poller
  std::optional<nhl::name_tags::RankedResult> shown_;
  double shown_at_ = 0;
};

}  // namespace nhl::ui
