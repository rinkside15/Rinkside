// Players' pictures beside their gamertags on the menus: draws what
// src/lobby_pictures.h found (a round Discord picture, or the first letter) in
// the gap the game left before each name. Under every other overlay window and
// never takes input.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>

#include <rex/ui/imgui_dialog.h>
#include <rex/ui/immediate_drawer.h>

namespace nhl::ui {

class NhlLobbyPictures : public rex::ui::ImGuiDialog {
 public:
  explicit NhlLobbyPictures(rex::ui::ImGuiDrawer* drawer);

 protected:
  void OnDraw(ImGuiIO& io) override;

 private:
  rex::ui::ImGuiDrawer* drawer_;
  // Picture address -> its texture, made on first use.
  std::unordered_map<std::string, std::unique_ptr<rex::ui::ImmediateTexture>> textures_;
};

}  // namespace nhl::ui
