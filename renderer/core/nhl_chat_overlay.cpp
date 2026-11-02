#include "renderer/core/nhl_chat_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include <atomic>
#include <mutex>

#include <rex/logging.h>
#include <rex/ui/keybinds.h>

#include "renderer/core/nhl_input_gate.h"
#include "renderer/core/nhl_settings.h"
#include "src/chat.h"
#include "src/frame_pacing.h"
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

// Pop-ups hidden (F6 / the box's HIDE button), remembered across restarts.
std::atomic<bool> g_hidden{false};

void SetHidden(bool hidden) {
  g_hidden.store(hidden, std::memory_order_relaxed);
  nhl::SaveSetting("chat_hidden", hidden ? "1" : "0");
  REXLOG_INFO("[chat] pop-ups {}", hidden ? "hidden" : "shown");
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

NhlChatDialog::NhlChatDialog(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {
  static std::once_flag bound;
  std::call_once(bound, [] {
    g_hidden.store(nhl::LoadBool("chat_hidden", false), std::memory_order_relaxed);
    rex::ui::RegisterBind("bind_nhl_chat_hide", "F6", "Hide / show chat messages",
                          [] { SetHidden(!g_hidden.load(std::memory_order_relaxed)); });
  });
}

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

// Top-right corner, always (menus and play): a newer RinkSide is out, and online
// services only take the newest.
void DrawUpdateNotice(ImGuiIO& io) {
  const std::string notice = nhl::chat::UpdateNotice();
  if (notice.empty()) return;
  ImFont* font = ChatFont();
  const float scale = std::clamp(io.DisplaySize.y / 1080.0f, 0.5f, 3.0f);
  const float size = 24.0f * scale, pad = 14.0f * scale, margin = 24.0f * scale;
  const float wrap = std::min(560.0f * scale, io.DisplaySize.x * 0.45f);
  ImFont* f = font ? font : ImGui::GetFont();
  const char* title = "NEW GAME UPDATE AVAILABLE";
  const ImVec2 title_size = f->CalcTextSizeA(size, FLT_MAX, 0.0f, title);
  const ImVec2 body_size = f->CalcTextSizeA(size * 0.85f, FLT_MAX, wrap, notice.c_str());
  const float w = std::max(title_size.x, body_size.x) + pad * 2 + 6.0f * scale;
  const float h = title_size.y + body_size.y + pad * 2 + 6.0f * scale;
  const ImVec2 min(io.DisplaySize.x - margin - w, margin), max(io.DisplaySize.x - margin, margin + h);
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  draw->AddRectFilled(min, max, IM_COL32(10, 22, 48, 235), 8.0f * scale);
  draw->AddRectFilled(min, ImVec2(min.x + 6.0f * scale, max.y), IM_COL32(242, 120, 30, 255), 8.0f * scale,
                      ImDrawFlags_RoundCornersLeft);
  const float tx = min.x + pad + 6.0f * scale;
  draw->AddText(f, size, ImVec2(tx, min.y + pad), IM_COL32(242, 120, 30, 255), title);
  draw->AddText(f, size * 0.85f, ImVec2(tx, min.y + pad + title_size.y + 6.0f * scale), IM_COL32(255, 255, 255, 255),
                notice.c_str(), nullptr, wrap);
}

void NhlChatDialog::OnDraw(ImGuiIO& io) {
  DrawUpdateNotice(io);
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
  // A new session: what both rooms hold so far counts as read.
  const bool game_open = nhl::chat::GameOpen();
  if (game_open && !game_was_open_)
    for (auto r : {nhl::chat::Room::kGame, nhl::chat::Room::kGlobal}) seen_[int(r)] = nhl::chat::Count(r);
  game_was_open_ = game_open;
  // Enter opens the box; in the menus T does too (it's a game key in play).
  const bool open_key = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                        (!nhl::frame_pacing::InGameplay() && ImGui::IsKeyPressed(ImGuiKey_T, false));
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
  // Tab switches rooms while the box is open (both are open in a session).
  if (open_ && game_open && nhl::chat::GlobalOpen() && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
    nhl::chat::Select(room == nhl::chat::Room::kGame ? nhl::chat::Room::kGlobal : nhl::chat::Room::kGame);
    focus_pending_ = true;
    last_typed_ = ImGui::GetTime();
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
  if (!open_ && g_hidden.load(std::memory_order_relaxed)) return;
  const size_t limit = open_ ? kShownOpen : kShownClosed;
  // Open: the selected room. Closed: what just arrived in either room.
  const nhl::chat::Room room = open_ ? nhl::chat::CurrentRoom() : nhl::chat::Room::kNone;
  if (open_) seen_[int(room)] = nhl::chat::Count(room);
  const bool both = nhl::chat::GameOpen() && nhl::chat::GlobalOpen();
  const uint64_t revision = nhl::chat::Revision();
  if (revision != messages_revision_ || limit != messages_limit_ || room != messages_room_) {
    messages_ = nhl::chat::Recent(room, limit);
    messages_revision_ = revision;
    messages_limit_ = limit;
    messages_room_ = room;
  }
  const auto& messages = messages_;
  const auto now = std::chrono::steady_clock::now();
  ImDrawList* draw = ImGui::GetBackgroundDrawList();
  ImFont* font = g_font ? g_font : ImGui::GetFont();
  const float size = (g_font ? kFontPixels * 0.82f : 13.0f) * scale;
  const float pad_x = 12.0f * scale, pad_y = 5.0f * scale, accent = 3.0f * scale;
  const float wrap = width - 2 * pad_x - accent;

  // Line layout bottom-up: each message is "Name: text", wrapped.
  // Pop-ups from both rooms mark the global ones.
  const char* kTag = "GLOBAL ";
  struct Line {
    const nhl::chat::Message* m;
    float alpha, height;
    std::string name;
    float text_width;
    float tag_width;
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
    const float tag_width = !open_ && both && it->room == nhl::chat::Room::kGlobal
                                ? font->CalcTextSizeA(size * 0.7f, FLT_MAX, 0, kTag).x
                                : 0.0f;
    const float name_width = tag_width + font->CalcTextSizeA(size, FLT_MAX, 0, name.c_str()).x;
    const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, wrap - name_width, it->text.c_str());
    lines.push_back({&*it, alpha, text.y + 2 * pad_y, name, name_width + text.x, tag_width});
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
    DrawHeader(scale, x, top, width, header, size);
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
    ImVec2 at(x + accent + pad_x, top + pad_y);
    if (l.tag_width > 0) {
      ShadowText(draw, font, size * 0.7f, ImVec2(at.x, at.y + size * 0.2f), Rgba(kCyan[0], kCyan[1], kCyan[2], l.alpha),
                 l.alpha, kTag);
      at.x += l.tag_width;
    }
    ShadowText(draw, font, size, at, NameColor(*l.m, l.alpha), l.alpha, l.name.c_str());
    const ImVec2 name_size = font->CalcTextSizeA(size, FLT_MAX, 0, l.name.c_str());
    ShadowText(draw, font, size, ImVec2(at.x + name_size.x, at.y), Rgba(255, 255, 255, l.alpha), l.alpha,
               l.m->text.c_str(), wrap - name_size.x - l.tag_width);
    y = top;
  }
}

// The open box's header strip: the room (GAME / GLOBAL tabs in a session),
// the key hints and the HIDE / SHOW button for the pop-ups. Clicks go through
// an invisible window over the strip.
void NhlChatDialog::DrawHeader(float scale, float x, float top, float width, float height, float size) {
  using nhl::chat::Room;
  ImFont* font = g_font ? g_font : ImGui::GetFont();
  const float text_size = size * 0.8f, label_small = size * 0.62f, pad_x = 12.0f * scale;
  const Room room = nhl::chat::CurrentRoom();
  const bool tabs = nhl::chat::GameOpen() && nhl::chat::GlobalOpen();
  const bool hidden = g_hidden.load(std::memory_order_relaxed);

  ImGui::SetNextWindowPos(ImVec2(x, top));
  ImGui::SetNextWindowSize(ImVec2(width, height));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::Begin("##nhl_chat_header", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
  ImDrawList* draw = ImGui::GetWindowDrawList();
  bool clicked = false;
  // A clickable label; returns true when clicked.
  auto button = [&](const char* id, float at, const char* label, float label_size, ImU32 color, bool underline) {
    const ImVec2 extent = font->CalcTextSizeA(label_size, FLT_MAX, 0, label);
    const float w = extent.x + 12.0f * scale;
    ImGui::SetCursorScreenPos(ImVec2(at - 6.0f * scale, top));
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, height));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) draw->AddRectFilled(ImVec2(at - 6.0f * scale, top + 2.0f * scale), ImVec2(at - 6.0f * scale + w, top + height),
                                     Rgba(255, 255, 255, 0.10f));
    draw->AddText(font, label_size, ImVec2(at, top + (height - extent.y) / 2 + 1.0f * scale), color, label);
    if (underline)
      draw->AddRectFilled(ImVec2(at - 6.0f * scale, top + height - 2.0f * scale), ImVec2(at - 6.0f * scale + w, top + height),
                          Rgba(kOrange[0], kOrange[1], kOrange[2], 1.0f));
    clicked |= pressed;
    return std::make_pair(pressed, w);
  };

  float left = x + pad_x;
  if (tabs) {
    for (Room r : {Room::kGame, Room::kGlobal}) {
      const uint64_t unread = r == room ? 0 : nhl::chat::Count(r) - seen_[int(r)];
      char label[32];
      std::snprintf(label, sizeof(label), unread ? "%s (%llu)" : "%s", r == Room::kGame ? "GAME" : "GLOBAL",
                    static_cast<unsigned long long>(std::min<uint64_t>(unread, 99)));
      const bool selected = r == room;
      auto [pressed, w] = button(r == Room::kGame ? "##tab_game" : "##tab_global", left, label, text_size,
                                 selected ? Rgba(255, 255, 255, 0.95f) : Rgba(150, 170, 195, 0.9f), selected);
      if (pressed) nhl::chat::Select(r);
      left += w + 4.0f * scale;
    }
  } else {
    const char* title = room == Room::kGlobal ? "GLOBAL CHAT" : "GAME CHAT";
    const ImVec2 extent = font->CalcTextSizeA(text_size, FLT_MAX, 0, title);
    draw->AddText(font, text_size, ImVec2(left, top + (height - extent.y) / 2 + 1.0f * scale), Rgba(255, 255, 255, 0.95f),
                  title);
    left += extent.x + 12.0f * scale;
  }

  const char* toggle = hidden ? "SHOW CHAT" : "HIDE CHAT";
  const float toggle_width = font->CalcTextSizeA(label_small, FLT_MAX, 0, toggle).x;
  const float toggle_at = x + width - pad_x - toggle_width;
  if (button("##chat_hide", toggle_at, toggle, label_small, Rgba(kOrange[0], kOrange[1], kOrange[2], 1.0f), false).first)
    SetHidden(!hidden);
  // Key hints in the space left between.
  const char* hint = !nhl::chat::CanSend() ? "NOT CONNECTED"
                     : tabs                ? "TAB  ROOM    ESC  CLOSE    F6  HIDE"
                                           : "ENTER  SEND    ESC  CLOSE    F6  HIDE";
  const ImVec2 hint_size = font->CalcTextSizeA(label_small, FLT_MAX, 0, hint);
  const float hint_at = toggle_at - 18.0f * scale - hint_size.x;
  if (hint_at > left)
    draw->AddText(font, label_small, ImVec2(hint_at, top + (height - hint_size.y) / 2 + 1.0f * scale), Rgba(150, 170, 195, 0.9f),
                  hint);
  ImGui::End();
  ImGui::PopStyleVar(2);
  // A click took the keyboard from the text box: give it back.
  if (clicked) {
    focus_pending_ = true;
    last_typed_ = ImGui::GetTime();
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
