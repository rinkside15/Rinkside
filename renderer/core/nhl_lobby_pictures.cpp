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

namespace {
// Picture address -> its texture, made on first use and kept for the session (a
// frame in flight may still draw one). Drawing happens on the UI thread only.
std::unordered_map<std::string, std::unique_ptr<rex::ui::ImmediateTexture>>& Textures() {
  static std::unordered_map<std::string, std::unique_ptr<rex::ui::ImmediateTexture>> textures;
  return textures;
}

rex::ui::ImmediateTexture* TextureOf(rex::ui::ImGuiDrawer* drawer, const nhl::lobby_pictures::Picture& picture) {
  rex::ui::ImmediateDrawer* immediate = drawer ? drawer->immediate_drawer() : nullptr;
  if (!immediate) return nullptr;
  auto& textures = Textures();
  auto it = textures.find(picture.url);
  if (it == textures.end()) {
    if (textures.size() >= kMaxTextures) return nullptr;
    it = textures.emplace(picture.url, nullptr).first;
  }
  if (!it->second) {
    it->second = immediate->CreateTexture(nhl::lobby_pictures::kPicturePixels, nhl::lobby_pictures::kPicturePixels,
                                          rex::ui::ImmediateTextureFilter::kLinear, false, picture.rgba.data());
  }
  return it->second.get();
}
}  // namespace

bool DrawPicture(ImDrawList* draw, rex::ui::ImGuiDrawer* drawer, const std::string& url, ImVec2 center,
                 float diameter, float alpha) {
  const auto picture = nhl::lobby_pictures::PictureFor(url);
  rex::ui::ImmediateTexture* texture = picture ? TextureOf(drawer, *picture) : nullptr;
  if (!texture) return false;
  const float r = diameter / 2;
  draw->AddImageRounded(reinterpret_cast<ImTextureID>(texture), ImVec2(center.x - r, center.y - r),
                        ImVec2(center.x + r, center.y + r), ImVec2(0, 0), ImVec2(1, 1),
                        IM_COL32(255, 255, 255, int(255 * alpha)), r);
  return true;
}

void DrawPerson(ImDrawList* draw, rex::ui::ImGuiDrawer* drawer, const std::string& name, ImVec2 center,
                float diameter, float alpha, ImU32 disc, ImU32 ink, ImFont* font) {
  const float r = diameter / 2;
  const auto picture = nhl::lobby_pictures::PictureForName(name);
  if (rex::ui::ImmediateTexture* texture = picture ? TextureOf(drawer, *picture) : nullptr) {
    draw->AddImageRounded(reinterpret_cast<ImTextureID>(texture), ImVec2(center.x - r, center.y - r),
                          ImVec2(center.x + r, center.y + r), ImVec2(0, 0), ImVec2(1, 1),
                          IM_COL32(255, 255, 255, int(255 * alpha)), r);
    return;
  }
  const ImU32 a = ImU32(255 * alpha * ((disc >> IM_COL32_A_SHIFT) & 0xFF) / 255) << IM_COL32_A_SHIFT;
  draw->AddCircleFilled(center, r, (disc & ~IM_COL32_A_MASK) | a, 32);
  const char letter[2] = {char(std::toupper(static_cast<unsigned char>(name.empty() ? '?' : name[0]))), 0};
  if (!font) font = ImGui::GetFont();
  const float size = diameter * 0.46f;
  const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0, letter);
  draw->AddText(font, size, ImVec2(center.x - extent.x / 2, center.y - extent.y / 2),
                (ink & ~IM_COL32_A_MASK) | (ImU32(255 * alpha) << IM_COL32_A_SHIFT), letter);
}

NhlLobbyPictures::NhlLobbyPictures(rex::ui::ImGuiDrawer* drawer)
    : rex::ui::ImGuiDialog(drawer), drawer_(drawer) {}

void NhlLobbyPictures::OnDraw(ImGuiIO& io) {
  const auto labels = nhl::lobby_pictures::Current();
  if (labels.empty()) return;
  // The game image fills the window's width or height, centred (the presenter's letterbox).
  const float scale = std::min(io.DisplaySize.x / kMenuWidth, io.DisplaySize.y / kMenuHeight);
  const ImVec2 origin((io.DisplaySize.x - kMenuWidth * scale) / 2, (io.DisplaySize.y - kMenuHeight * scale) / 2);
  ImDrawList* draw = ImGui::GetBackgroundDrawList();
  for (const auto& label : labels) {
    const float d = label.size * scale, r = d / 2;
    const ImVec2 center(origin.x + label.x * scale + r, origin.y + label.y * scale);
    rex::ui::ImmediateTexture* texture = label.picture ? TextureOf(drawer_, *label.picture) : nullptr;
    if (texture) {
      draw->AddImageRounded(reinterpret_cast<ImTextureID>(texture), ImVec2(center.x - r, center.y - r),
                            ImVec2(center.x + r, center.y + r), ImVec2(0, 0), ImVec2(1, 1),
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
