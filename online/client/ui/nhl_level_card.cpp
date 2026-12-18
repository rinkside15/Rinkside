#include "online/client/ui/nhl_level_card.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>

#include <rex/logging.h>

#include "online/client/ui/nhl_chat_overlay.h"
#include "online/client/ui/nhl_level_badge.h"
#include "online/client/profile/level_card.h"

namespace nhl::ui {
namespace {

using level_badge::TierOf;

ImU32 Rgba(uint32_t rgb, float a) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(a, 0.0f, 1.0f) * 255.0f));
}

float Ease(float x) {
  x = std::clamp(x, 0.0f, 1.0f);
  return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x);
}

// A line's place on the level scale: the level plus how far into it (100 at the top).
double Progress(const name_tags::OtpLine& l) {
  if (l.level >= level_badge::kMaxLevel) return level_badge::kMaxLevel;
  const double next = l.level_next > 0 ? l.level_next : 1;
  return std::max(l.level, 1) + std::clamp(l.level_xp / next, 0.0, 0.999);
}

int XpForLevel(int level) { return 400 + 20 * (level - 1); }

// The card's timeline, seconds after the match's XP came in.
constexpr float kRowsAt = 0.25f, kRowEvery = 0.22f, kBarAt = 1.45f, kBarFor = 1.9f;

}  // namespace

void DrawLevelCard(ImGuiIO& io) {
  const auto card = level_card::Current();
  static uint64_t logged_serial = 0, logged_done = 0, logged_up = 0;
  static double after_at = 0;
  static uint64_t after_serial = 0;
  if (!card) return;
  const double now = level_card::Now();
  const float t = float(now - card->shown_at);
  if (card->after && after_serial != card->serial) {
    after_serial = card->serial;
    after_at = now;
  }
  const float ta = card->after ? float(now - after_at) : -1.0f;

  ImDrawList* d = ImGui::GetForegroundDrawList();
  ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
  const ImVec2 ds = io.DisplaySize;
  const float s = std::clamp(ds.y / 1080.0f, 0.4f, 3.0f);
  const float in = Ease(t / 0.3f);

  // The line now and where it ends (the badge, bar and numbers move from one to the other).
  name_tags::OtpLine before = card->before.value_or(name_tags::OtpLine{});
  if (before.level < 1) before.level = 1, before.level_xp = 0, before.level_next = XpForLevel(1);
  const name_tags::OtpLine after = card->after.value_or(before);
  const int gained = card->after ? after.last_xp_game + after.last_xp_win + after.last_xp_grade + after.last_xp_stats : 0;
  const double p0 = Progress(before), p1 = std::max(Progress(after), p0);
  const float bar = ta < 0 ? 0.0f : Ease((ta - kBarAt) / kBarFor);
  const double p = p0 + (p1 - p0) * bar;
  const int level_now = std::min(int(std::floor(p)), level_badge::kMaxLevel);
  const bool leveled = level_now > before.level;
  const auto& tier = TierOf(level_now);

  // Backdrop: opaque, so the game's own progress screen underneath never shows; a glow of the tier's colour.
  d->AddRectFilledMultiColor(ImVec2(0, 0), ds, Rgba(0x0E1626, 1), Rgba(0x0E1626, 1), Rgba(0x04070D, 1), Rgba(0x04070D, 1));
  {
    const ImVec2 c(ds.x * 0.5f, ds.y * 0.46f);
    for (int i = 10; i >= 1; --i)
      d->AddCircleFilled(c, ds.y * 0.06f * float(i), Rgba(tier.mid, 0.018f * in), 64);
  }

  // The panel.
  const float pw = 980 * s, ph = 500 * s;
  const ImVec2 o(ds.x * 0.5f - pw / 2, ds.y * 0.47f - ph / 2 + (1.0f - in) * 24 * s);
  d->AddRectFilled(ImVec2(o.x + 6 * s, o.y + 10 * s), ImVec2(o.x + pw + 6 * s, o.y + ph + 10 * s), Rgba(0x000000, 0.35f * in), 18 * s);
  d->AddRectFilledMultiColor(o, ImVec2(o.x + pw, o.y + ph), Rgba(0x18233A, in), Rgba(0x18233A, in), Rgba(0x0C1322, in),
                             Rgba(0x0C1322, in));
  d->AddRect(o, ImVec2(o.x + pw, o.y + ph), Rgba(tier.mid, 0.55f * in), 0, 0, 2 * s);
  d->AddRectFilled(o, ImVec2(o.x + pw, o.y + 6 * s), Rgba(tier.mid, in));

  const auto text = [&](const std::string& str, float size, uint32_t rgb, ImVec2 at, float a = 1.0f, float align = 0.0f) {
    const ImVec2 ts = font->CalcTextSizeA(size * s, FLT_MAX, 0, str.c_str());
    const ImVec2 pos(at.x - ts.x * align, at.y);
    d->AddText(font, size * s, ImVec2(pos.x + 2 * s, pos.y + 2 * s), Rgba(0x000000, 0.45f * a * in), str.c_str());
    d->AddText(font, size * s, pos, Rgba(rgb, a * in), str.c_str());
    return ts;
  };

  // Header: MATCH XP, the gamertag on the right.
  text("MATCH XP", 24, 0x9FB0C8, ImVec2(o.x + 36 * s, o.y + 26 * s));
  text(card->gamertag, 24, 0xFFFFFF, ImVec2(o.x + pw - 36 * s, o.y + 26 * s), 0.9f, 1.0f);
  d->AddLine(ImVec2(o.x + 36 * s, o.y + 66 * s), ImVec2(o.x + pw - 36 * s, o.y + 66 * s), Rgba(0xFFFFFF, 0.12f * in), 1.5f * s);

  // The badge, popping when the level goes up.
  {
    static int last_level = 0;
    static double pop_at = -10;
    if (level_now != last_level) {
      if (last_level != 0 && level_now > last_level) pop_at = now;
      last_level = level_now;
    }
    const float pop = float(now - pop_at);
    const float bump = pop < 0.45f ? 1.0f + 0.18f * std::sin(pop / 0.45f * 3.14159f) : 1.0f;
    const ImVec2 c(o.x + 200 * s, o.y + 270 * s);
    if (pop < 1.2f)
      for (int i = 6; i >= 1; --i)
        d->AddCircleFilled(c, 40 * s * float(i), Rgba(tier.light, 0.05f * (1.0f - pop / 1.2f)), 48);
    level_badge::Draw(d, font, c, 118 * s * bump, level_now, in, now);
  }

  // Right side: LEVEL N and the tier, the bar, the XP, the parts.
  const float rx = o.x + 400 * s, rw = pw - 400 * s - 44 * s;
  char buf[96];
  std::snprintf(buf, sizeof(buf), "LEVEL %d", level_now);
  const ImVec2 lts = text(buf, 52, 0xFFFFFF, ImVec2(rx, o.y + 92 * s));
  text(tier.name, 24, tier.light, ImVec2(rx + lts.x + 16 * s, o.y + 116 * s));
  if (leveled) {
    const float since = ta - kBarAt;
    const float a = std::clamp(since * 3.0f, 0.0f, 1.0f);
    text("LEVEL UP!", 30, 0xFFD45A, ImVec2(o.x + pw - 44 * s, o.y + 108 * s), a, 1.0f);
  }

  const float by = o.y + 170 * s, bh = 20 * s;
  const float fill = level_now >= level_badge::kMaxLevel ? 1.0f : float(p - std::floor(p));
  d->AddRectFilled(ImVec2(rx, by), ImVec2(rx + rw, by + bh), Rgba(0xFFFFFF, 0.10f * in), bh / 2);
  // What this match adds, shown ahead of the moving fill (only within the level it started in).
  if (card->after && level_now == before.level && level_now < level_badge::kMaxLevel) {
    const float to = level_now == after.level ? float(Progress(after) - level_now) : 1.0f;
    d->AddRectFilled(ImVec2(rx, by), ImVec2(rx + rw * to, by + bh), Rgba(tier.light, 0.25f * in), bh / 2);
  }
  if (fill > 0.0f)
    d->AddRectFilledMultiColor(ImVec2(rx, by), ImVec2(rx + rw * fill, by + bh), Rgba(tier.mid, in), Rgba(tier.light, in),
                               Rgba(tier.light, in), Rgba(tier.mid, in));
  {
    const int next = level_now >= level_badge::kMaxLevel ? 0 : XpForLevel(level_now);
    if (next > 0)
      std::snprintf(buf, sizeof(buf), "%d / %d XP", int(std::lround(fill * next)), next);
    else
      std::snprintf(buf, sizeof(buf), "TOP LEVEL");
    text(buf, 22, 0xB8C4D6, ImVec2(rx, by + bh + 10 * s));
    if (card->after) {
      std::snprintf(buf, sizeof(buf), "+%d XP", gained);
      text(buf, 26, tier.light, ImVec2(rx + rw, by + bh + 8 * s), 1.0f, 1.0f);
    }
  }

  // The parts.
  const float ry = by + 84 * s, row_h = 40 * s;
  const struct {
    const char* label;
    int value;
  } rows[] = {{"Game played", after.last_xp_game},
              {"Win", after.last_xp_win},
              {"Performance grade", after.last_xp_grade},
              {"Stats", after.last_xp_stats}};
  if (card->after) {
    for (int i = 0; i < 4; ++i) {
      const float a = std::clamp((ta - kRowsAt - kRowEvery * float(i)) / 0.25f, 0.0f, 1.0f);
      const float y = ry + row_h * float(i) + (1.0f - a) * 8 * s;
      text(rows[i].label, 26, 0xDDE4EE, ImVec2(rx, y), a);
      std::snprintf(buf, sizeof(buf), "+%d", rows[i].value);
      text(buf, 26, rows[i].value > 0 ? 0xFFFFFF : 0x6F7C90, ImVec2(rx + rw, y), a, 1.0f);
    }
    const float a = std::clamp((ta - kRowsAt - kRowEvery * 4.0f) / 0.25f, 0.0f, 1.0f);
    const float ty = ry + row_h * 4.0f + 8 * s;
    d->AddLine(ImVec2(rx, ty - 4 * s), ImVec2(rx + rw, ty - 4 * s), Rgba(0xFFFFFF, 0.18f * a * in), 1.5f * s);
    text("TOTAL", 28, tier.light, ImVec2(rx, ty + 4 * s), a);
    std::snprintf(buf, sizeof(buf), "+%d XP", gained);
    text(buf, 28, tier.light, ImVec2(rx + rw, ty + 4 * s), a, 1.0f);
  } else {
    const int dots = int(t * 3.0f) % 4;
    std::string waiting = card->gave_up ? "XP shows on your card once the server counts the match."
                                        : "Adding up your match" + std::string(size_t(dots), '.');
    text(waiting, 26, 0xB8C4D6, ImVec2(rx, ry + 40 * s));
  }

  // Footer: A to continue (the game's own screen underneath takes the press).
  {
    const ImVec2 c(ds.x * 0.5f - 70 * s, o.y + ph + 52 * s);
    d->AddCircleFilled(c, 19 * s, Rgba(0x3DB04B, in), 32);
    const ImVec2 ats = font->CalcTextSizeA(24 * s, FLT_MAX, 0, "A");
    d->AddText(font, 24 * s, ImVec2(c.x - ats.x / 2, c.y - ats.y / 2), Rgba(0xFFFFFF, in), "A");
    text("Continue", 28, 0xFFFFFF, ImVec2(c.x + 30 * s, c.y - 16 * s));
  }

  // Logs for the rigs: shown, the XP in, the level up.
  if (logged_serial != card->serial) {
    logged_serial = card->serial;
    REXLOG_INFO("[level-card] drawn: level {} {}/{} ({}x{})", before.level, before.level_xp, before.level_next, ds.x, ds.y);
  }
  if (card->after && bar >= 1.0f && logged_done != card->serial) {
    logged_done = card->serial;
    REXLOG_INFO("[level-card] bar done: +{} XP, level {} -> {} ({}/{})", gained, before.level, after.level, after.level_xp,
                after.level_next);
  }
  if (leveled && logged_up != card->serial) {
    logged_up = card->serial;
    REXLOG_INFO("[level-card] level up: {} -> {}", before.level, level_now);
  }
}

}  // namespace nhl::ui
