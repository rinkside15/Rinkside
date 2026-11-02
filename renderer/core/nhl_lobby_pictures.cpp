#include "renderer/core/nhl_lobby_pictures.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>

#include <rex/ui/imgui_drawer.h>

#include "renderer/core/nhl_chat_overlay.h"
#include "src/lobby_pictures.h"

namespace nhl::ui {
namespace {
// The menus' space (src/lobby_pictures.h) and the game image's 16:9 shape.
constexpr float kMenuWidth = 1280, kMenuHeight = 720;
constexpr ImU32 kLetterDisc = IM_COL32(242, 242, 238, 255);  // the website's dark-theme initial
constexpr ImU32 kLetterInk = IM_COL32(14, 14, 13, 255);
// Textures are kept for the session (a frame in flight may still be drawing one);
// past this many, new pictures show the letter.
constexpr size_t kMaxTextures = 256;
}  // namespace

NhlLobbyPictures::NhlLobbyPictures(rex::ui::ImGuiDrawer* drawer)
    : rex::ui::ImGuiDialog(drawer), drawer_(drawer) {}

void NhlLobbyPictures::OnDraw(ImGuiIO& io) {
  const auto labels = nhl::lobby_pictures::Current();
  if (labels.empty()) return;
  // The game image fills the window's width or height, centred (the presenter's letterbox).
  const float scale = std::min(io.DisplaySize.x / kMenuWidth, io.DisplaySize.y / kMenuHeight);
  const ImVec2 origin((io.DisplaySize.x - kMenuWidth * scale) / 2, (io.DisplaySize.y - kMenuHeight * scale) / 2);
  ImDrawList* draw = ImGui::GetBackgroundDrawList();
  rex::ui::ImmediateDrawer* immediate = drawer_ ? drawer_->immediate_drawer() : nullptr;
  for (const auto& label : labels) {
    const float d = label.size * scale, r = d / 2;
    const ImVec2 center(origin.x + label.x * scale + r, origin.y + label.y * scale);
    const ImVec2 p0(center.x - r, center.y - r), p1(center.x + r, center.y + r);
    rex::ui::ImmediateTexture* texture = nullptr;
    if (label.picture && immediate) {
      auto it = textures_.find(label.picture->url);
      if (it == textures_.end() && textures_.size() < kMaxTextures)
        it = textures_.emplace(label.picture->url, nullptr).first;
      if (it != textures_.end() && !it->second) {
        it->second = immediate->CreateTexture(nhl::lobby_pictures::kPicturePixels, nhl::lobby_pictures::kPicturePixels,
                                        rex::ui::ImmediateTextureFilter::kLinear, false, label.picture->rgba.data());
      }
      if (it != textures_.end()) texture = it->second.get();
    }
    if (texture) {
      draw->AddImageRounded(reinterpret_cast<ImTextureID>(texture), p0, p1, ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32(255, 255, 255, int(255 * label.alpha)), r);
    } else {
      const ImU32 a = ImU32(255 * label.alpha) << IM_COL32_A_SHIFT;
      draw->AddCircleFilled(center, r, (kLetterDisc & ~IM_COL32_A_MASK) | a, 32);
      const char letter[2] = {char(std::toupper(static_cast<unsigned char>(label.name.empty() ? '?' : label.name[0]))),
                              0};
      ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
      const float size = d * 0.58f;
      const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0, letter);
      draw->AddText(font, size, ImVec2(center.x - extent.x / 2, center.y - extent.y / 2),
                    (kLetterInk & ~IM_COL32_A_MASK) | a, letter);
    }
  }
}

}  // namespace nhl::ui
