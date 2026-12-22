// Stand-in for the SDK (card_previews builds the cards without the game).
#pragma once
struct ImGuiIO;
namespace rex::ui {
class ImGuiDrawer;
class ImGuiDialog {
 public:
  explicit ImGuiDialog(ImGuiDrawer*) {}
  virtual ~ImGuiDialog() = default;

 protected:
  virtual void OnDraw(ImGuiIO&) {}
};
}  // namespace rex::ui
