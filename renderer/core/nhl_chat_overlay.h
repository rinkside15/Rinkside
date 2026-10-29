// In-game text chat box (src/chat.h), drawn with the SDK ImGui drawer.
//
// Enter (in the menus also T) opens a text box in the lower-left corner, Enter
// sends, Esc cancels; the game ignores the controller while the box is open.
// In an online game the box has two tabs, GAME and GLOBAL (Tab or a click
// switches). Recent lines show above it, see-through, and hide themselves a few
// seconds after arriving (an empty box closes itself too), so they stay out of
// the way of play. F6, the box's HIDE button or the button on popped-up lines
// stops lines popping up (remembered); Enter still opens the box.
// Styled after the game's menus: navy panels, an orange accent, white input
// bar, condensed type (Windows' Bahnschrift).
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/imgui_dialog.h>
#include "src/chat.h"

struct ImFont;
struct ImFontAtlas;

namespace nhl::ui {

// The chat font (Bahnschrift at 26 px), or null before AddFont / if missing.
ImFont* ChatFont();

// Whether chat lines are kept from popping up (saved in the settings).
bool ChatHidden();
void SetChatHidden(bool hidden);

class NhlChatDialog : public rex::ui::ImGuiDialog {
 public:
  explicit NhlChatDialog(rex::ui::ImGuiDrawer* drawer);
  ~NhlChatDialog();

  // From the app's OnConfigureFonts: adds the chat font to the atlas.
  static void AddFont(ImFontAtlas* atlas);

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  // Returns the top of what it drew (bottom when nothing).
  float DrawMessages(ImGuiIO& io, float scale, float x, float bottom, float width);
  // The open box's header: the room tabs (or the room's name) and HIDE.
  void DrawHeader(float scale, float x, float top, float width);
  // A small HIDE CHAT button above lines that popped up.
  void DrawHideButton(float scale, float x, float top);
  void DrawInput(ImGuiIO& io, float scale, float x, float bottom, float width);
  void Close();

  bool open_ = false;
  bool focus_pending_ = false;
  int closed_frame_ = -1;  // the frame the box closed (its Enter must not reopen it)
  double last_typed_ = 0;  // ImGui time of the last keystroke (idle close)
  char buffer_[128] = {};
  std::vector<nhl::chat::Message> messages_;
  uint64_t messages_revision_ = UINT64_MAX;
  size_t messages_limit_ = 0;
};

}  // namespace nhl::ui
