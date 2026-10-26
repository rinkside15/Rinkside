// RinkSide's look, shared by the launcher (tools/launcher/main.cpp) and the
// in-game F1 menu (renderer/core/nhl_overlay.cpp) so the two match. ImGui only:
// fonts, textures and HTTP stay with each program.

#pragma once

#include <imgui.h>

namespace rinkside {

// The launcher's palette and shapes, written into `s` (sizes unscaled).
inline void ApplyStyle(ImGuiStyle& s) {
  ImGui::StyleColorsDark(&s);
  s.WindowRounding = 12;
  s.ChildRounding = 10;
  s.FrameRounding = 7;
  s.GrabRounding = 7;
  s.TabRounding = 7;
  s.FramePadding = ImVec2(12, 8);
  s.ItemSpacing = ImVec2(8, 8);
  s.WindowPadding = ImVec2(18, 16);
  s.ChildBorderSize = 1;
  s.WindowBorderSize = 0;
  ImVec4* c = s.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.035f, 0.055f, 0.085f, 1);
  c[ImGuiCol_ChildBg] = ImVec4(0.065f, 0.095f, 0.14f, 1);
  c[ImGuiCol_Border] = ImVec4(0.13f, 0.19f, 0.26f, 1);
  c[ImGuiCol_FrameBg] = ImVec4(0.09f, 0.14f, 0.20f, 1);
  c[ImGuiCol_Button] = ImVec4(0.10f, 0.47f, 0.58f, 1);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.13f, 0.60f, 0.70f, 1);
  c[ImGuiCol_ButtonActive] = ImVec4(0.08f, 0.38f, 0.48f, 1);
  c[ImGuiCol_Header] = ImVec4(0.09f, 0.18f, 0.24f, 1);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.10f, 0.27f, 0.34f, 1);
  c[ImGuiCol_HeaderActive] = ImVec4(0.08f, 0.38f, 0.48f, 1);
  c[ImGuiCol_Tab] = ImVec4(0.07f, 0.11f, 0.16f, 1);
  c[ImGuiCol_TabHovered] = ImVec4(0.10f, 0.27f, 0.34f, 1);
  c[ImGuiCol_TabSelected] = ImVec4(0.08f, 0.38f, 0.48f, 1);
  c[ImGuiCol_Separator] = ImVec4(0.13f, 0.19f, 0.26f, 1);
}

// A section heading: dim title over a rule. `font` (semibold) when there is one,
// at the current text size.
inline void Section(const char* title, ImFont* font = nullptr) {
  ImGui::Spacing();
  if (font) ImGui::PushFont(font, 0.0f);
  ImGui::TextDisabled("%s", title);
  if (font) ImGui::PopFont();
  ImGui::Separator();
  ImGui::Spacing();
}

// Ranks by rating (the match server's thresholds).
inline const char* EloRankName(int rating) {
  if (rating >= 1500) return "Hall of Fame";
  if (rating >= 1300) return "All-Star";
  if (rating >= 1100) return "Starter";
  if (rating >= 900) return "Prospect";
  return "Rookie";
}
inline ImVec4 EloRankColor(int rating) {
  if (rating >= 1500) return ImVec4(0.94f, 0.75f, 0.35f, 1);
  if (rating >= 1300) return ImVec4(0.76f, 0.58f, 0.96f, 1);
  if (rating >= 1100) return ImVec4(0.40f, 0.72f, 1.0f, 1);
  if (rating >= 900) return ImVec4(0.40f, 0.84f, 0.68f, 1);
  return ImVec4(0.65f, 0.72f, 0.80f, 1);
}
inline int EloRankIndex(int rating) {
  if (rating >= 1500) return 4;
  if (rating >= 1300) return 3;
  if (rating >= 1100) return 2;
  if (rating >= 900) return 1;
  return 0;
}

}  // namespace rinkside
