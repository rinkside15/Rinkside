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
#include "renderer/core/rinkside_style.h"
#include "src/chat.h"
#include "src/frame_pacing.h"
#include "src/name_tags.h"

namespace nhl::ui {
namespace {

ImFont* g_font = nullptr;
constexpr float kFontPixels = 26.0f;  // at 1080p; scaled with the screen height

constexpr float kCardPad = 14.0f, kInputHeight = 46.0f, kHeaderHeight = 46.0f;  // at 1080p
constexpr int kShownClosed = 5;   // lines shown while the box is closed
constexpr int kShownOpen = 8;     // and while typing
// Rocket League-style: lines hide themselves soon after arriving, and an
// empty box closes itself when the player stops typing.
constexpr float kHoldSeconds = 5.0f, kFadeSeconds = 1.5f, kIdleCloseSeconds = 8.0f;

// RinkSide's look (the launcher, the website, the F1 menu): its palette in the
// player's theme, Archivo, soft rounded cards and pills.
ImU32 Col(const ImVec4& c, float alpha = 1.0f) {
  return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alpha));
}
ImFont* Regular() {
  const auto& f = rinkside::GetFonts();
  return f.regular ? f.regular : g_font ? g_font : ImGui::GetFont();
}
ImFont* Semibold() {
  const auto& f = rinkside::GetFonts();
  return f.semibold ? f.semibold : Regular();
}
ImFont* Bold() {
  const auto& f = rinkside::GetFonts();
  return f.bold ? f.bold : Semibold();
}
// A card's backing: the theme's raised surface, nearly opaque, over a soft shadow.
ImVec4 CardColor() {
  const rinkside::Palette& p = rinkside::P();
  return p.dark ? p.ground2 : p.paper;
}
void Card(ImDrawList* draw, ImVec2 min, ImVec2 max, float radius, float alpha, float scale) {
  for (int i = 3; i >= 1; --i) {  // the shadow: a few wider, fainter copies
    const float g = float(i) * 2.0f * scale;
    draw->AddRectFilled(ImVec2(min.x - g * 0.5f, min.y - g * 0.2f), ImVec2(max.x + g * 0.5f, max.y + g),
                        IM_COL32(0, 0, 0, int(alpha * (rinkside::P().dark ? 40 : 18) / i)), radius + g);
  }
  draw->AddRectFilled(min, max, Col(CardColor(), (rinkside::P().dark ? 0.94f : 0.96f) * alpha), radius);
}

// Pop-ups hidden (F6 / the box's HIDE button), remembered across restarts.
std::atomic<bool> g_hidden{false};

void SetHidden(bool hidden) {
  g_hidden.store(hidden, std::memory_order_relaxed);
  nhl::SaveSetting("chat_hidden", hidden ? "1" : "0");
  REXLOG_INFO("[chat] pop-ups {}", hidden ? "hidden" : "shown");
}

ImU32 NameColor(const nhl::chat::Message& m, float alpha) {
  // The sender's gamertag colour (rank / role, src/name_tags.h) when known: made for
  // dark grounds, so pulled towards the ink on the light theme to stay readable.
  const rinkside::Palette& p = rinkside::P();
  if (auto style = nhl::name_tags::ForGamertag(m.from); style && style->color != 0xFFFFFF) {
    const ImVec4 tag = rinkside::Rgb(style->color);
    return Col(p.dark ? tag : rinkside::Mix(tag, p.ink, 0.45f), alpha);
  }
  return Col(m.mine ? p.blue : p.ink, alpha);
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
// services only take the newest. A card with a red dot, as the website flags news.
void DrawUpdateNotice(ImGuiIO& io) {
  const std::string notice = nhl::chat::UpdateNotice();
  if (notice.empty()) return;
  const rinkside::Palette& p = rinkside::P();
  const float scale = std::clamp(io.DisplaySize.y / 1080.0f, 0.5f, 3.0f);
  const float title_size = 21.0f * scale, body_size = 18.0f * scale;
  const float pad = 18.0f * scale, margin = 24.0f * scale, dot = 10.0f * scale;
  const float wrap = std::min(520.0f * scale, io.DisplaySize.x * 0.42f);
  const char* title = "New update available";
  const ImVec2 t = Bold()->CalcTextSizeA(title_size, FLT_MAX, 0.0f, title);
  const ImVec2 b = Regular()->CalcTextSizeA(body_size, FLT_MAX, wrap, notice.c_str());
  const float text_x = pad + dot + 10.0f * scale;
  const float w = text_x + std::max(t.x, b.x) + pad;
  const float h = pad + t.y + 6.0f * scale + b.y + pad;
  const ImVec2 min(io.DisplaySize.x - margin - w, margin), max(io.DisplaySize.x - margin, margin + h);
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  Card(draw, min, max, 18.0f * scale, 1.0f, scale);
  draw->AddCircleFilled(ImVec2(min.x + pad + dot / 2, min.y + pad + t.y / 2), dot / 2, Col(p.red), 20);
  draw->AddText(Bold(), title_size, ImVec2(min.x + text_x, min.y + pad), Col(p.ink), title);
  draw->AddText(Regular(), body_size, ImVec2(min.x + text_x, min.y + pad + t.y + 6.0f * scale), Col(p.ink2),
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
  const float width = std::max(460.0f * scale, io.DisplaySize.x * 0.27f);
  const float bottom = io.DisplaySize.y - 110.0f * scale;
  // Open: the card's padding, the input row and the gap above it under the messages.
  const float pad = kCardPad * scale, input_height = kInputHeight * scale;
  DrawMessages(io, scale, x, open_ ? bottom - pad - input_height - 10.0f * scale : bottom, width);
  if (open_) DrawInput(io, scale, x + pad, bottom - pad, width - 2 * pad);
}

void NhlChatDialog::DrawMessages(ImGuiIO& io, float scale, float x, float bottom, float width) {
  if (!open_ && g_hidden.load(std::memory_order_relaxed)) return;
  const rinkside::Palette& p = rinkside::P();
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
  ImFont* name_font = Semibold();
  ImFont* text_font = Regular();
  const float size = 20.0f * scale, chip_size = 14.0f * scale;
  const float pad = kCardPad * scale;
  // Closed, each line is its own little card; open, lines sit in the box's card.
  const float line_pad_x = open_ ? pad : 14.0f * scale, line_pad_y = open_ ? 5.0f * scale : 8.0f * scale;
  const float gap = open_ ? 0.0f : 6.0f * scale;
  const float wrap = width - 2 * line_pad_x;

  // Line layout bottom-up: each message is "Name  text", wrapped. Pop-ups from
  // both rooms mark the global ones with a chip.
  const char* kChip = "Global";
  struct Line {
    const nhl::chat::Message* m;
    float alpha, height;
    float text_width;
    float chip_width;
  };
  std::vector<Line> lines;
  for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
    float alpha = 1.0f;
    if (!open_) {
      const float age = std::chrono::duration<float>(now - it->at).count();
      if (age >= kHoldSeconds + kFadeSeconds) break;  // older ones are gone too
      if (age > kHoldSeconds) alpha = 1.0f - (age - kHoldSeconds) / kFadeSeconds;
    }
    const float chip_width = !open_ && both && it->room == nhl::chat::Room::kGlobal
                                 ? name_font->CalcTextSizeA(chip_size, FLT_MAX, 0, kChip).x + 16.0f * scale
                                 : 0.0f;
    const float lead = chip_width + (chip_width > 0 ? 8.0f * scale : 0.0f) +
                       name_font->CalcTextSizeA(size, FLT_MAX, 0, it->from.c_str()).x + 8.0f * scale;
    const ImVec2 text = text_font->CalcTextSizeA(size, FLT_MAX, wrap - lead, it->text.c_str());
    lines.push_back({&*it, alpha, text.y + 2 * line_pad_y, lead + text.x, chip_width});
  }
  if (lines.empty() && !open_) return;

  float y = bottom;
  if (open_) {
    // One card for the whole box: the header, the lines, the input under them.
    float total = 0;
    for (const Line& l : lines) total += l.height;
    const float header = kHeaderHeight * scale;
    const float card_bottom = bottom + 10.0f * scale + kInputHeight * scale + pad;
    const float top = bottom - total - 8.0f * scale - header;
    Card(draw, ImVec2(x, top), ImVec2(x + width, card_bottom), 20.0f * scale, 1.0f, scale);
    draw->AddRectFilled(ImVec2(x + pad, top + header), ImVec2(x + width - pad, top + header + 1.0f), Col(p.rule));
    DrawHeader(scale, x, top, width, header, size);
    if (lines.empty()) {
      const char* none = "No messages yet. Say hi.";
      draw->AddText(text_font, size * 0.9f, ImVec2(x + pad, bottom - size * 1.4f), Col(p.ink3), none);
    }
  }
  for (const Line& l : lines) {
    const float top = y - l.height;
    if (!open_) {
      const float w = l.text_width + 2 * line_pad_x;
      Card(draw, ImVec2(x, top), ImVec2(x + std::min(w, width), y), 14.0f * scale, l.alpha, scale);
    }
    ImVec2 at(x + line_pad_x, top + line_pad_y);
    if (l.chip_width > 0) {
      const float ch = chip_size + 8.0f * scale, cy = at.y + (size - ch) / 2 + 1.0f * scale;
      draw->AddRectFilled(ImVec2(at.x, cy), ImVec2(at.x + l.chip_width, cy + ch), Col(p.ground3, l.alpha), ch / 2);
      draw->AddText(name_font, chip_size, ImVec2(at.x + 8.0f * scale, cy + 4.0f * scale), Col(p.ink2, l.alpha), kChip);
      at.x += l.chip_width + 8.0f * scale;
    }
    // Name in the sender's tag colour, then the text after it (wrapping in the space left).
    draw->AddText(name_font, size, at, NameColor(*l.m, l.alpha), l.m->from.c_str());
    const float name_w = name_font->CalcTextSizeA(size, FLT_MAX, 0, l.m->from.c_str()).x + 8.0f * scale;
    draw->AddText(text_font, size, ImVec2(at.x + name_w, at.y), Col(p.ink, l.alpha), l.m->text.c_str(), nullptr,
                  wrap - (at.x - x - line_pad_x) - name_w);
    y = top - gap;
  }
  (void)io;
}

// The open box's header: the room (a Game / Global pill switch in a session), the
// key hints and Hide / Show chat for the pop-ups. Clicks go through an invisible
// window over the strip.
void NhlChatDialog::DrawHeader(float scale, float x, float top, float width, float height, float size) {
  using nhl::chat::Room;
  const rinkside::Palette& p = rinkside::P();
  ImFont* semi = Semibold();
  const float pad = kCardPad * scale, label = size * 0.8f, hint_size_px = size * 0.68f;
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
  const float mid = top + height / 2;

  float left = x + pad;
  if (tabs) {
    // The F1 menu's segmented control: a pill track, the chosen room raised in it.
    const char* names[] = {"Game", "Global"};
    const Room rooms[] = {Room::kGame, Room::kGlobal};
    char labels[2][24];
    float widths[2];
    for (int i = 0; i < 2; ++i) {
      const uint64_t unread = rooms[i] == room ? 0 : nhl::chat::Count(rooms[i]) - seen_[int(rooms[i])];
      std::snprintf(labels[i], sizeof(labels[i]), unread ? "%s  %llu" : "%s", names[i],
                    static_cast<unsigned long long>(std::min<uint64_t>(unread, 99)));
      widths[i] = semi->CalcTextSizeA(label, FLT_MAX, 0, labels[i]).x + 28.0f * scale;
    }
    const float track_h = 32.0f * scale, inset = 3.0f * scale, track_top = mid - track_h / 2;
    draw->AddRectFilled(ImVec2(left, track_top), ImVec2(left + widths[0] + widths[1] + 2 * inset, track_top + track_h),
                        Col(p.ground3), track_h / 2);
    float at = left + inset;
    for (int i = 0; i < 2; ++i) {
      const bool selected = rooms[i] == room;
      const ImVec2 a(at, track_top + inset), b(at + widths[i], track_top + track_h - inset);
      ImGui::SetCursorScreenPos(a);
      if (ImGui::InvisibleButton(i ? "##tab_global" : "##tab_game", ImVec2(widths[i], b.y - a.y))) {
        nhl::chat::Select(rooms[i]);
        clicked = true;
      }
      if (selected) draw->AddRectFilled(a, b, Col(p.dark ? p.ground : p.paper), (b.y - a.y) / 2);
      const ImVec2 ts = semi->CalcTextSizeA(label, FLT_MAX, 0, labels[i]);
      draw->AddText(semi, label, ImVec2(a.x + (widths[i] - ts.x) / 2, mid - ts.y / 2),
                    Col(selected ? p.ink : p.ink2), labels[i]);
      at += widths[i];
    }
    left = at + inset + 12.0f * scale;
  } else {
    const char* title = room == Room::kGlobal ? "Global chat" : "Game chat";
    const ImVec2 ts = Bold()->CalcTextSizeA(size * 0.95f, FLT_MAX, 0, title);
    draw->AddText(Bold(), size * 0.95f, ImVec2(left, mid - ts.y / 2), Col(p.ink), title);
    left += ts.x + 12.0f * scale;
  }

  // Hide / Show chat: a ghost pill at the right.
  const char* toggle = hidden ? "Show chat" : "Hide chat";
  const ImVec2 tsz = semi->CalcTextSizeA(hint_size_px, FLT_MAX, 0, toggle);
  const float tw = tsz.x + 24.0f * scale, th = 30.0f * scale;
  const ImVec2 ta(x + width - pad - tw, mid - th / 2);
  ImGui::SetCursorScreenPos(ta);
  if (ImGui::InvisibleButton("##chat_hide", ImVec2(tw, th))) {
    SetHidden(!hidden);
    clicked = true;
  }
  draw->AddRectFilled(ta, ImVec2(ta.x + tw, ta.y + th), Col(ImGui::IsItemHovered() ? p.ground3 : p.ground2, 1.0f),
                      th / 2);
  draw->AddText(semi, hint_size_px, ImVec2(ta.x + 12.0f * scale, mid - tsz.y / 2), Col(p.ink2), toggle);
  // Key hints in the space left between.
  const char* hint = !nhl::chat::CanSend() ? "Not connected"
                     : tabs                ? "Tab  room  \xC2\xB7  Esc  close  \xC2\xB7  F6  hide"
                                           : "Enter  send  \xC2\xB7  Esc  close  \xC2\xB7  F6  hide";
  const ImVec2 hs = Regular()->CalcTextSizeA(hint_size_px, FLT_MAX, 0, hint);
  const float hint_at = ta.x - 14.0f * scale - hs.x;
  if (hint_at > left) draw->AddText(Regular(), hint_size_px, ImVec2(hint_at, mid - hs.y / 2), Col(p.ink3), hint);
  ImGui::End();
  ImGui::PopStyleVar(2);
  // A click took the keyboard from the text box: give it back.
  if (clicked) {
    focus_pending_ = true;
    last_typed_ = ImGui::GetTime();
  }
}

// The text field: a rounded field inside the open card (x, width: the card's
// inner edges; bottom: above its padding), the count at its right.
void NhlChatDialog::DrawInput(ImGuiIO& io, float scale, float x, float bottom, float width) {
  const rinkside::Palette& p = rinkside::P();
  const float height = kInputHeight * scale, size = 20.0f * scale, pad_x = 16.0f * scale;
  ImGui::SetNextWindowPos(ImVec2(x, bottom - height));
  ImGui::SetNextWindowSize(ImVec2(width, height));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, height / 2);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_WindowBg, Col(p.dark ? p.ground : p.ground2));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, Col(p.ink));
  ImGui::PushStyleColor(ImGuiCol_TextDisabled, Col(p.ink3));
  ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, Col(p.blue, 0.35f));
  ImGui::PushStyleColor(ImGuiCol_NavHighlight, IM_COL32(0, 0, 0, 0));
  ImGui::PushFont(Regular(), size);
  ImGui::Begin("##nhl_chat_input", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar);
  char count[16];
  std::snprintf(count, sizeof(count), "%zu/%zu", std::strlen(buffer_), nhl::chat::kMaxLength);
  const ImVec2 count_size = Regular()->CalcTextSizeA(size * 0.8f, FLT_MAX, 0, count);
  ImGui::SetCursorPos(ImVec2(pad_x, (height - ImGui::GetFrameHeight()) / 2));
  ImGui::SetNextItemWidth(width - 2 * pad_x - count_size.x - 12.0f * scale);
  if (focus_pending_) {
    ImGui::SetKeyboardFocusHere();
    focus_pending_ = false;
  }
  const bool sent = ImGui::InputTextWithHint("##chat", nhl::chat::CanSend() ? "Message" : "Chat connects in an online game",
                                             buffer_, nhl::chat::kMaxLength + 1,
                                             ImGuiInputTextFlags_EnterReturnsTrue);
  if (ImGui::IsItemEdited()) last_typed_ = ImGui::GetTime();
  const ImVec2 origin = ImGui::GetWindowPos();
  ImGui::GetWindowDrawList()->AddText(Regular(), size * 0.8f,
                                      ImVec2(origin.x + width - pad_x - count_size.x, origin.y + (height - count_size.y) / 2),
                                      Col(p.ink3), count);
  const bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  ImGui::End();
  ImGui::PopFont();
  ImGui::PopStyleColor(6);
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
