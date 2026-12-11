#include "renderer/core/nhl_scorer_banner.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "renderer/core/nhl_chat_overlay.h"
#include "renderer/core/nhl_lobby_pictures.h"
#include "src/name_tags.h"

namespace nhl::ui {
namespace {

constexpr float kSlideIn = 0.3f, kHold = 5.5f, kFadeOut = 0.6f;
constexpr uint32_t kBrand = 0xF26A21;  // RinkSide orange: a player with no tag colour

ImU32 Color(uint32_t rgb, float alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(alpha, 0.0f, 1.0f) * 255));
}

std::string Number(int v) { return v < 0 ? std::string("-") : std::to_string(v); }

}  // namespace

NhlScorerBanner::NhlScorerBanner(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer), drawer_(drawer) {
  nhl::scorer_banner::Enabled();  // starts the NHL_SCORER_BANNER_TEST preview
}

void NhlScorerBanner::OnDraw(ImGuiIO& io) {
  if (auto latest = nhl::scorer_banner::Latest(); latest && latest->serial != seen_serial_) {
    seen_serial_ = latest->serial;
    shown_ = std::move(latest);
    shown_at_ = ImGui::GetTime();
  } else if (latest && shown_ && latest->serial == shown_->serial && latest->revision != shown_->revision) {
    shown_ = std::move(latest);  // its career line came in: same banner, same timing
  }
  if (!shown_) return;
  const auto& b = *shown_;
  const float t = float(ImGui::GetTime() - shown_at_);
  if (t > kSlideIn + kHold + kFadeOut) {
    shown_.reset();
    return;
  }
  const float in = std::clamp(t / kSlideIn, 0.0f, 1.0f);
  const float ease = 1.0f - (1.0f - in) * (1.0f - in);
  const float alpha = t > kSlideIn + kHold ? 1.0f - (t - kSlideIn - kHold) / kFadeOut : ease;

  // 0.8: a step smaller than the rank-up card, so it covers less of the play.
  const float s = 0.8f * std::clamp(io.DisplaySize.y / 1080.0f, 0.4f, 3.0f);
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
  const float base = ChatFont() ? 26.0f : 13.0f;
  const auto text_size = [&](const std::string& str, float size) {
    return font->CalcTextSizeA(size * s, FLT_MAX, 0, str.c_str());
  };
  const auto text = [&](const std::string& str, float size, uint32_t rgb, ImVec2 at) {
    draw->AddText(font, size * s, ImVec2(at.x + 1.5f * s, at.y + 1.5f * s), IM_COL32(0, 0, 0, int(170 * alpha)),
                  str.c_str());
    draw->AddText(font, size * s, at, Color(rgb, alpha), str.c_str());
  };

  const auto style = nhl::name_tags::ForGamertag(b.gamertag);
  const uint32_t accent = style ? style->color : kBrand;

  // The rank-up card's look (renderer/core/nhl_rating_card.cpp): a navy panel with an accent
  // stripe on top and the orange line at the bottom, an icon column (here the scorer's
  // picture in a glow) and a text column. It rises from the bottom instead of dropping in.
  const float w = 620 * s, h = 196 * s;
  const float x = (io.DisplaySize.x - w) / 2;
  const float y = io.DisplaySize.y - (90 * s + h) * ease;
  draw->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(8, 20, 38, int(230 * alpha)));
  draw->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + 4 * s), Color(accent, alpha));
  draw->AddRectFilled(ImVec2(x, y + h - 2 * s), ImVec2(x + w, y + h), Color(kBrand, alpha * 0.9f));

  // Icon column: the Discord picture (or initial) in a ring of the tag colour, glowing.
  const ImVec2 icon(x + 110 * s, y + h / 2 + 2 * s);
  const float pulse = 0.8f + 0.2f * std::sin(t * 4.0f);
  for (int i = 10; i >= 1; --i)
    draw->AddCircleFilled(icon, 100 * s * pulse * float(i) / 10.0f, Color(accent, alpha * 0.05f), 48);
  DrawPerson(draw, drawer_, b.gamertag, icon, 136 * s, alpha, Color(accent, 1.0f), IM_COL32(255, 255, 255, 255), font);
  draw->AddCircle(icon, 70 * s, Color(accent, alpha), 48, 4 * s);

  // Text column: header, the gamertag, then the career line in four cells.
  const float tx = x + 225 * s, tw = w - (tx - x) - 26 * s;
  float ty = y + 18 * s;
  text("SCORED BY", base * 0.7f, accent, ImVec2(tx, ty));
  ty += 26 * s;
  float name_size = base * 1.55f;
  while (name_size > base * 0.8f && text_size(b.gamertag, name_size).x > tw) name_size -= 1.0f;
  const ImVec2 ns = text_size(b.gamertag, name_size);
  text(b.gamertag, name_size, 0xFFFFFF, ImVec2(tx, ty + (text_size("Ag", base * 1.55f).y - ns.y) / 2));
  ty += text_size("Ag", base * 1.55f).y + 10 * s;

  const struct {
    const char* label;
    int value;
  } stats[] = {{"GOALS", b.goals}, {"ASSISTS", b.assists}, {"POINTS", b.points}, {"GAMES", b.games}};
  const float cell = tw / 4;
  const float value_h = text_size("0", base * 1.2f).y;
  draw->AddLine(ImVec2(tx, ty - 4 * s), ImVec2(tx + tw, ty - 4 * s), Color(0xFFFFFF, alpha * 0.15f), 1.0f * s);
  for (int i = 0; i < 4; ++i) {
    const float cx = tx + cell * float(i);
    text(Number(stats[i].value), base * 1.2f, i == 2 ? accent : 0xFFFFFF, ImVec2(cx, ty + 2 * s));
    text(stats[i].label, base * 0.5f, 0x9FB3CC, ImVec2(cx, ty + value_h + 4 * s));
    if (i > 0)
      draw->AddLine(ImVec2(cx - 10 * s, ty + 6 * s), ImVec2(cx - 10 * s, ty + value_h + 16 * s),
                    Color(0x9FB3CC, alpha * 0.35f), 1.5f * s);
  }
}

}  // namespace nhl::ui
