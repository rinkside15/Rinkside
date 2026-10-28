#include "renderer/core/nhl_chat_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include <rex/logging.h>

#include "renderer/core/nhl_input_gate.h"
#include "src/chat.h"
#include "src/name_tags.h"

namespace nhl::ui {
namespace {

ImFont* g_font = nullptr;
constexpr float kFontPixels = 26.0f;  // at 1080p; scaled with the screen height

// The game's menu palette.
constexpr ImU32 Rgba(int r, int g, int b, float a) {
  return IM_COL32(r, g, b, int(a * 255.0f + 0.5f));
}
constexpr int kNavy[3] = {8, 20, 38};
constexpr int kOrange[3] = {242, 106, 33};
constexpr int kCyan[3] = {63, 184, 240};

constexpr int kShownClosed = 5;   // lines shown while the box is closed
constexpr int kShownOpen = 8;     // and while typing
// Rocket League-style: lines hide themselves soon after arriving, and an
// empty box closes itself when the player stops typing.
constexpr float kHoldSeconds = 5.0f, kFadeSeconds = 1.5f, kIdleCloseSeconds = 8.0f;

// Text with a soft drop shadow so it reads on ice without a solid backing.
void ShadowText(ImDrawList* draw, ImFont* font, float size, ImVec2 at, ImU32 color, float alpha,
                const char* text, float wrap = 0.0f) {
  const float o = std::max(1.0f, size * 0.07f);
  const ImU32 shadow = IM_COL32(0, 0, 0, int(170 * alpha));
  draw->AddText(font, size, ImVec2(at.x + o, at.y + o), shadow, text, nullptr, wrap);
  draw->AddText(font, size, at, color, text, nullptr, wrap);
}

ImU32 NameColor(const nhl::chat::Message& m, float alpha) {
  // The sender's gamertag color (rank / role, src/name_tags.h) when known.
  if (auto style = nhl::name_tags::ForGamertag(m.from)) {
    const uint32_t c = style->color;
    return Rgba((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, alpha);
  }
  return m.mine ? Rgba(170, 220, 255, alpha) : Rgba(255, 196, 150, alpha);
}

}  // namespace

ImFont* ChatFont() { return g_font; }

NhlChatDialog::NhlChatDialog(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}

NhlChatDialog::~NhlChatDialog() { nhl::g_chat_typing.store(false, std::memory_order_relaxed); }

void NhlChatDialog::AddFont(ImFontAtlas* atlas) {
  // Bahnschrift (Windows 10+) is a condensed DIN-style sans close to the game's
  // menu type; Segoe UI Semibold, then ImGui's own font, if it's missing.
  for (const char* path : {"C:\\Windows\\Fonts\\bahnschrift.ttf", "C:\\Windows\\Fonts\\seguisb.ttf",
                           "C:\\Windows\\Fonts\\segoeui.ttf"}) {
    if (!std::filesystem::exists(path)) continue;
    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 2;
    g_font = atlas->AddFontFromFileTTF(path, kFontPixels, &config, atlas->GetGlyphRangesDefault());
    if (g_font) {
      REXLOG_INFO("[chat] font {}", path);
      return;
    }
  }
}

void NhlChatDialog::OnDraw(ImGuiIO& io) {
  const nhl::chat::Room room = nhl::chat::CurrentRoom();
  if (room == nhl::chat::Room::kNone) {
    if (open_) {  // the room went away (an offline match started): close the box
      open_ = false;
      closed_frame_ = ImGui::GetFrameCount();
      nhl::g_chat_typing.store(false, std::memory_order_relaxed);
    }
    return;
  }
  const int frame = ImGui::GetFrameCount();
  // Enter opens the box; in the menus' global room T does too.
  const bool open_key = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                        (room == nhl::chat::Room::kGlobal && ImGui::IsKeyPressed(ImGuiKey_T, false));
  if (!open_ && frame != closed_frame_ && !io.WantTextInput && open_key) {
    open_ = true;
    focus_pending_ = true;
    buffer_[0] = 0;
    last_typed_ = ImGui::GetTime();
  }
  if (open_ && buffer_[0] == 0 && ImGui::GetTime() - last_typed_ > kIdleCloseSeconds) {
    open_ = false;
    closed_frame_ = frame;
  }
  nhl::g_chat_typing.store(open_, std::memory_order_relaxed);

  const float scale = std::clamp(io.DisplaySize.y / 1080.0f, 0.5f, 3.0f);
  const float x = 28.0f * scale;
  const float width = std::max(440.0f * scale, io.DisplaySize.x * 0.27f);
  const float bottom = io.DisplaySize.y - 110.0f * scale;
  const float input_height = 44.0f * scale;
  DrawMessages(io, scale, x, open_ ? bottom - input_height : bottom, width);
  if (open_) DrawInput(io, scale, x, bottom, width);
}

void NhlChatDialog::DrawMessages(ImGuiIO& io, float scale, float x, float bottom, float width) {
  const size_t limit = open_ ? kShownOpen : kShownClosed;
  const uint64_t revision = nhl::chat::Revision();
  if (revision != messages_revision_ || limit != messages_limit_) {
    messages_ = nhl::chat::Recent(limit);
    messages_revision_ = revision;
    messages_limit_ = limit;
  }
  const auto& messages = messages_;
  const auto now = std::chrono::steady_clock::now();
  ImDrawList* draw = ImGui::GetBackgroundDrawList();
  ImFont* font = g_font ? g_font : ImGui::GetFont();
  const float size = (g_font ? kFontPixels * 0.82f : 13.0f) * scale;
  const float pad_x = 12.0f * scale, pad_y = 5.0f * scale, accent = 3.0f * scale;
  const float wrap = width - 2 * pad_x - accent;

  // Line layout bottom-up: each message is "Name: text", wrapped.
  struct Line {
    const nhl::chat::Message* m;
    float alpha, height;
    std::string name;
    float text_width;
  };
  std::vector<Line> lines;
  for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
    float alpha = 1.0f;
    if (!open_) {
      const float age = std::chrono::duration<float>(now - it->at).count();
      if (age >= kHoldSeconds + kFadeSeconds) break;  // older ones are gone too
      if (age > kHoldSeconds) alpha = 1.0f - (age - kHoldSeconds) / kFadeSeconds;
    }
    const std::string name = it->from + ": ";
    const float name_width = font->CalcTextSizeA(size, FLT_MAX, 0, name.c_str()).x;
    const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, wrap - name_width, it->text.c_str());
    lines.push_back({&*it, alpha, text.y + 2 * pad_y, name, name_width + text.x});
  }
  if (lines.empty() && !open_) return;

  float y = bottom;
  if (open_) {
    // One panel behind all lines while typing, with the menus' header strip.
    float total = 0;
    for (const Line& l : lines) total += l.height;
    const float header = 26.0f * scale;
    const float top = bottom - total - header - 6.0f * scale;
    draw->AddRectFilled(ImVec2(x, top), ImVec2(x + width, bottom), Rgba(kNavy[0], kNavy[1], kNavy[2], 0.45f));
    draw->AddRectFilled(ImVec2(x, top), ImVec2(x + width, top + 2.0f * scale),
                        Rgba(kOrange[0], kOrange[1], kOrange[2], 1.0f));
    const char* title = nhl::chat::CurrentRoom() == nhl::chat::Room::kGlobal ? "GLOBAL CHAT" : "GAME CHAT";
    draw->AddText(font, size * 0.8f, ImVec2(x + pad_x, top + 6.0f * scale), Rgba(255, 255, 255, 0.95f), title);
    const char* hint = nhl::chat::CanSend() ? "ENTER  SEND     ESC  CLOSE" : "NOT CONNECTED";
    const ImVec2 hint_size = font->CalcTextSizeA(size * 0.62f, FLT_MAX, 0, hint);
    draw->AddText(font, size * 0.62f, ImVec2(x + width - pad_x - hint_size.x, top + 8.0f * scale),
                  Rgba(150, 170, 195, 0.9f), hint);
  }
  for (const Line& l : lines) {
    const float top = y - l.height;
    if (!open_) {
      // Each line on its own strip so it reads over the ice.
      draw->AddRectFilled(ImVec2(x, top), ImVec2(x + accent + l.text_width + 2 * pad_x, y - 2.0f * scale),
                          Rgba(kNavy[0], kNavy[1], kNavy[2], 0.22f * l.alpha));
    }
    const int* bar = l.m->mine ? kCyan : kOrange;
    draw->AddRectFilled(ImVec2(x, top), ImVec2(x + accent, y - 2.0f * scale), Rgba(bar[0], bar[1], bar[2], l.alpha));
    // Name in the sender's tag color, then the text after it (wrapping in the
    // space left on the line).
    const ImVec2 at(x + accent + pad_x, top + pad_y);
    ShadowText(draw, font, size, at, NameColor(*l.m, l.alpha), l.alpha, l.name.c_str());
    const ImVec2 name_size = font->CalcTextSizeA(size, FLT_MAX, 0, l.name.c_str());
    ShadowText(draw, font, size, ImVec2(at.x + name_size.x, at.y), Rgba(255, 255, 255, l.alpha), l.alpha,
               l.m->text.c_str(), wrap - name_size.x);
    y = top;
  }
}

void NhlChatDialog::DrawInput(ImGuiIO& io, float scale, float x, float bottom, float width) {
  const float height = 44.0f * scale;
  ImGui::SetNextWindowPos(ImVec2(x, bottom - height));
  ImGui::SetNextWindowSize(ImVec2(width, height));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * scale, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
  // The menus' selected-item look: white bar, navy text.
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(236, 240, 245, 200));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(kNavy[0], kNavy[1], kNavy[2], 255));
  ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, IM_COL32(kCyan[0], kCyan[1], kCyan[2], 110));
  ImGui::PushStyleColor(ImGuiCol_NavHighlight, IM_COL32(0, 0, 0, 0));
  if (g_font) ImGui::PushFont(g_font);
  ImGui::Begin("##nhl_chat_input", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar);
  ImGui::SetWindowFontScale(scale * (g_font ? 0.82f : 1.4f));
  ImDrawList* draw = ImGui::GetWindowDrawList();
  const ImVec2 origin = ImGui::GetWindowPos();
  // "SAY" tab on the left in navy with the orange underline.
  const float tab = 64.0f * scale;
  draw->AddRectFilled(origin, ImVec2(origin.x + tab, origin.y + height), IM_COL32(kNavy[0], kNavy[1], kNavy[2], 255));
  draw->AddRectFilled(ImVec2(origin.x, origin.y + height - 3.0f * scale), ImVec2(origin.x + tab, origin.y + height),
                      IM_COL32(kOrange[0], kOrange[1], kOrange[2], 255));
  const ImVec2 say = ImGui::CalcTextSize("SAY");
  draw->AddText(ImVec2(origin.x + (tab - say.x) / 2, origin.y + (height - say.y) / 2), IM_COL32_WHITE, "SAY");

  char count[16];
  std::snprintf(count, sizeof(count), "%zu/%zu", std::strlen(buffer_), nhl::chat::kMaxLength);
  const ImVec2 count_size = ImGui::CalcTextSize(count);
  ImGui::SetCursorPos(ImVec2(tab + 4.0f * scale, (height - ImGui::GetFrameHeight()) / 2));
  ImGui::SetNextItemWidth(width - tab - count_size.x - 28.0f * scale);
  if (focus_pending_) {
    ImGui::SetKeyboardFocusHere();
    focus_pending_ = false;
  }
  const bool sent = ImGui::InputTextWithHint("##chat", nhl::chat::CanSend() ? "Type a message" : "Chat connects in an online game",
                                             buffer_, nhl::chat::kMaxLength + 1,
                                             ImGuiInputTextFlags_EnterReturnsTrue);
  if (ImGui::IsItemEdited()) last_typed_ = ImGui::GetTime();
  ImGui::SameLine();
  ImGui::SetCursorPosY((height - count_size.y) / 2);
  ImGui::TextColored(ImVec4(0.45f, 0.5f, 0.58f, 1.0f), "%s", count);
  const bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  ImGui::End();
  if (g_font) ImGui::PopFont();
  ImGui::PopStyleColor(5);
  ImGui::PopStyleVar(5);

  if (sent || cancel) {
    if (sent && nhl::chat::CanSend()) nhl::chat::Post(buffer_);
    buffer_[0] = 0;
    open_ = false;
    closed_frame_ = ImGui::GetFrameCount();
    nhl::g_chat_typing.store(false, std::memory_order_relaxed);
  }
  (void)io;
}

}  // namespace nhl::ui
