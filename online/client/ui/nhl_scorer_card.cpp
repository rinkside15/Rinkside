#include "online/client/ui/nhl_scorer_card.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "online/client/profile/name_tags.h"
#include "online/client/ui/nhl_card_draw.h"
#include "online/client/ui/nhl_level_badge.h"
#include "online/client/ui/nhl_lobby_pictures.h"
#include "shared/renderer/core/rinkside_style.h"

namespace nhl::ui {
namespace {

using namespace scorer_backgrounds;

constexpr uint32_t kBrand = 0xF26A21;  // RinkSide orange: a player with no tag colour
constexpr uint32_t kGold = 0xF5C518, kGoldLight = 0xFFE58A, kGoldDark = 0x9A6A12, kInk = 0x0B0D13;
constexpr float kLean = 0.21f;  // how far the plates and the lettering lean, across per up

// Which of the scorer's goals this game it is.
std::string Ordinal(int goal) {
  switch (goal) {
    case 1: return "FIRST GOAL";
    case 2: return "SECOND GOAL";
    case 3: return "HAT TRICK";
    default: return std::to_string(goal) + (goal % 10 == 1 && goal != 11 ? "ST" : goal % 10 == 2 && goal != 12 ? "ND" : goal % 10 == 3 && goal != 13 ? "RD" : "TH") + " GOAL";
  }
}

// 0 at `from`, 1 at `to`, easing out.
float Ease(float t, float from, float to) {
  const float f = std::clamp((t - from) / (to - from), 0.0f, 1.0f);
  return 1 - (1 - f) * (1 - f) * (1 - f);
}

float Luma(uint32_t c) { return 0.299f * float((c >> 16) & 0xFF) + 0.587f * float((c >> 8) & 0xFF) + 0.114f * float(c & 0xFF); }

// `c` with white mixed in until it is at least this bright.
uint32_t AtLeast(uint32_t c, float luma) {
  const float l = Luma(c);
  return l >= luma ? c : Mix(c, 0xFFFFFF, (luma - l) / (255 - l));
}

struct Pen {
  ImDrawList* d;
  ImFont* font;
  float s, alpha;

  ImU32 C(uint32_t rgb, float a = 1) const { return Color(rgb, alpha * a); }
  ImVec2 Size(const std::string& str, float size) const { return font->CalcTextSizeA(size * s, FLT_MAX, 0, str.c_str()); }
  // Text at `at`, leaning like the plates when `lean`, its colour running from `top` to `bottom`.
  void Text(const std::string& str, float size, ImVec2 at, uint32_t top, uint32_t bottom, float a = 1, bool lean = false, float shadow = 0.75f) const {
    if (shadow > 0) Lay(str, size, ImVec2(at.x + 1.2f * s, at.y + 1.6f * s), 0x000000, 0x000000, a * shadow, lean);
    Lay(str, size, at, top, bottom, a, lean);
  }
  // A leaning plate from x0 to x1 (at its foot), its colour running down it.
  void Plate(float x0, float x1, float y0, float y1, uint32_t top, uint32_t bottom, float a, bool square_left = false) const {
    const float k = (y1 - y0) * kLean;
    GradientQuad(d, ImVec2(x0 + (square_left ? 0 : k), y0), ImVec2(x1 + k, y0), ImVec2(x1, y1), ImVec2(x0, y1), C(top, a), C(top, a), C(bottom, a), C(bottom, a));
  }

  // The halo of a glowing name tag, for Text to go over: rings of copies in the tag's glow colour, the widest breathing, then a
  // thin dark edge, so the letters stay sharp on it. Up to 44 copies: keep it to one short line.
  void Halo(const std::string& str, float size, ImVec2 at, uint32_t glow, float a, float breath) const {
    const struct {
      float radius, alpha;
      int copies;
    } rings[] = {{8.0f, 0.045f * (0.75f + 0.5f * breath), 14}, {5.0f, 0.075f, 12}, {2.6f, 0.12f, 10}};
    const auto ring = [&](float radius, uint32_t rgb, float alpha, int copies) {
      for (int i = 0; i < copies; ++i) {
        const float turn = 6.2832f * (float(i) + 0.5f) / float(copies);
        Lay(str, size, ImVec2(at.x + std::cos(turn) * radius * s, at.y + std::sin(turn) * radius * s), rgb, rgb, alpha, false);
      }
    };
    for (const auto& q : rings) ring(q.radius, glow, a * q.alpha, q.copies);
    ring(1.1f, 0x05070C, a * 0.38f, 8);
  }

 private:
  void Lay(const std::string& str, float size, ImVec2 at, uint32_t top, uint32_t bottom, float a, bool lean) const {
    const int first = d->VtxBuffer.Size;
    d->AddText(font, size * s, at, C(top, a), str.c_str());
    const float h = size * s, foot = at.y + h * 0.8f;
    for (int i = first; i < d->VtxBuffer.Size; ++i) {
      ImDrawVert& v = d->VtxBuffer[i];
      if (top != bottom) v.col = C(Mix(top, bottom, std::clamp((v.pos.y - at.y - h * 0.2f) / (h * 0.62f), 0.0f, 1.0f)), a);
      if (lean) v.pos.x += (foot - v.pos.y) * kLean;
    }
  }
};

// The frame: a bevelled metal edge round a rectangle, a light running along its top.
void Frame(const Pen& p, ImVec2 a, ImVec2 b, uint32_t light, uint32_t mid, uint32_t dark, float t) {
  const float w = 2.2f * p.s;
  p.d->AddRect(ImVec2(a.x - w - 0.6f * p.s, a.y - w - 0.6f * p.s), ImVec2(b.x + w + 0.6f * p.s, b.y + w + 0.6f * p.s), p.C(0x000000, 0.75f), 0, 0, 1.2f * p.s);
  const float mx = (a.x + b.x) / 2;
  p.d->AddRectFilledMultiColor(ImVec2(a.x - w, a.y - w), ImVec2(mx, a.y), p.C(mid), p.C(light), p.C(light), p.C(mid));
  p.d->AddRectFilledMultiColor(ImVec2(mx, a.y - w), ImVec2(b.x + w, a.y), p.C(light), p.C(mid), p.C(mid), p.C(light));
  p.d->AddRectFilledMultiColor(ImVec2(a.x - w, b.y), ImVec2(mx, b.y + w), p.C(dark), p.C(mid), p.C(mid), p.C(dark));
  p.d->AddRectFilledMultiColor(ImVec2(mx, b.y), ImVec2(b.x + w, b.y + w), p.C(mid), p.C(dark), p.C(dark), p.C(mid));
  VGradient(p.d, ImVec2(a.x - w, a.y), ImVec2(a.x, b.y), p.C(mid), p.C(dark));
  VGradient(p.d, ImVec2(b.x, a.y), ImVec2(b.x + w, b.y), p.C(mid), p.C(dark));
  // The glint: once as the card opens, then every few seconds.
  const float run = std::fmod(t + 2.6f, 3.2f) / 1.1f;
  if (run < 1) {
    const float x = a.x + (b.x - a.x) * run, r = 46 * p.s, x0 = std::max(a.x, x - r), x1 = std::min(b.x, x + r);
    p.d->AddRectFilledMultiColor(ImVec2(x0, a.y - w), ImVec2(x, a.y), p.C(0xFFFFFF, 0), p.C(0xFFFFFF, 0.95f), p.C(0xFFFFFF, 0.95f), p.C(0xFFFFFF, 0));
    p.d->AddRectFilledMultiColor(ImVec2(x, a.y - w), ImVec2(x1, a.y), p.C(0xFFFFFF, 0.95f), p.C(0xFFFFFF, 0), p.C(0xFFFFFF, 0), p.C(0xFFFFFF, 0.95f));
  }
}

}  // namespace

void DrawScorerCard(ImDrawList* draw, rex::ui::ImGuiDrawer* drawer, const nhl::scorer_banner::Banner& b, const std::string& background,
                    ImVec2 top_left, float s, float alpha, float t, float pointer_x) {
  const auto& fonts = rinkside::GetFonts();
  const Pen p{draw, fonts.display ? fonts.display : ImGui::GetFont(), s, alpha};
  const auto style = nhl::name_tags::ForGamertag(b.gamertag);
  const uint32_t accent = style ? style->color : kBrand;
  const int goals = std::max(b.goals_this_game, 1);
  const bool hat_trick = goals >= 3;
  const float x = top_left.x, y = top_left.y, w = kScorerCardWidth * s, tab_h = kScorerTabHeight * s, h = (kScorerCardHeight - kScorerTabHeight) * s;
  const ImVec2 b0(x, y + tab_h), b1(x + w, y + tab_h + h);
  const float open = Ease(t, 0, 0.38f), flash = 1 - std::clamp((t - 0.05f) / 0.5f, 0.0f, 1.0f), beat = 0.5f + 0.5f * std::sin(t * 4.2f);
  // The metal: steel for a goal, gold from the hat trick on.
  const uint32_t light = hat_trick ? 0xFFF3C4 : 0xF4F7FC, mid = hat_trick ? 0xD9A02A : 0x98A2B4, dark = hat_trick ? 0x6E4A0C : 0x3A4150;

  // A soft shadow, so it reads on white ice, and the goal light's glow behind the plate, dying away.
  const float right = x + w * open;
  for (int i = 10; i >= 1; --i) {
    const float g = float(i) * 1.1f * s;
    draw->AddRectFilled(ImVec2(x - g, b0.y - g + 4 * s), ImVec2(right + g, b1.y + g + 4 * s), p.C(0x000000, 0.045f), 2 * s + g);
  }
  Glow(draw, ImVec2(x + 70 * s, b0.y - 4 * s), 150 * s, 46 * s, hat_trick ? 0xFFB020 : 0xFF2A1A, alpha * (0.55f * flash + (hat_trick ? 0.12f + 0.10f * beat : 0.10f * beat)));

  // It opens from the picture outwards.
  draw->PushClipRect(ImVec2(x - 20 * s, y - 40 * s), ImVec2(x + (w + 20 * s) * open, b1.y + 40 * s), true);

  // --- The body
  const uint32_t picture = PictureColorOf(b.gamertag);
  Find(background).draw({draw, b0, b1, s, alpha, t, accent, p.font, picture});
  const float strip = 23 * s, foot = b1.y - strip;
  VGradient(draw, b0, ImVec2(b1.x, b0.y + 16 * s), p.C(0xFFFFFF, 0.10f), p.C(0xFFFFFF, 0));

  // The picture's plate: the player's colour, dark, leaning into the card, with two bars after it.
  const float face = 78 * s, lean = h * kLean;
  p.Plate(x, x + face, b0.y, b1.y, Mix(accent, kInk, 0.42f), Mix(accent, kInk, 0.84f), 1, true);
  p.Plate(x + face, x + face + 4 * s, b0.y, b1.y, Mix(accent, 0xFFFFFF, 0.25f), accent, 1);
  p.Plate(x + face + 7 * s, x + face + 8.6f * s, b0.y, b1.y, light, mid, 0.8f);

  // The strip the career line stands on, from the bars to the right edge.
  const float sx = x + face + 8.6f * s;
  GradientQuad(draw, ImVec2(sx + strip * kLean, foot), ImVec2(b1.x, foot), b1, ImVec2(sx, b1.y), p.C(0x05070C, 0.80f), p.C(0x05070C, 0.60f), p.C(0x05070C, 0.60f), p.C(0x05070C, 0.80f));
  draw->AddRectFilledMultiColor(ImVec2(sx + strip * kLean, foot), ImVec2(b1.x - 40 * s, foot + 1 * s), p.C(0xFFFFFF, 0.30f), p.C(0xFFFFFF, 0), p.C(0xFFFFFF, 0), p.C(0xFFFFFF, 0.30f));

  // A sheen crosses the card as it opens.
  if (const float run = (t - 0.25f) / 0.75f; run > 0 && run < 1) {
    draw->PushClipRect(b0, b1, true);
    const float at = b0.x + (w + 160 * s) * run - 80 * s, r = 34 * s;
    const ImU32 on = p.C(0xFFFFFF, 0.34f * std::sin(run * 3.1416f)), off = p.C(0xFFFFFF, 0);
    GradientQuad(draw, ImVec2(at - r + lean, b0.y), ImVec2(at + lean, b0.y), ImVec2(at, b1.y), ImVec2(at - r, b1.y), off, on, on, off);
    GradientQuad(draw, ImVec2(at + lean, b0.y), ImVec2(at + r + lean, b0.y), ImVec2(at + r, b1.y), ImVec2(at, b1.y), on, off, off, on);
    draw->PopClipRect();
  }

  // The scorer's picture in a metal ring.
  const ImVec2 eye(x + 42 * s, b0.y + h / 2);
  const float r = 29 * s;
  Glow(draw, eye, r * 1.5f, r * 1.5f, Mix(accent, 0xFFFFFF, 0.3f), alpha * (0.45f + 0.4f * flash));
  draw->AddCircleFilled(eye, r + 3.6f * s, p.C(0x05070C, 0.9f), 48);
  DrawPerson(draw, drawer, b.gamertag, eye, r * 2, alpha, Color(Mix(accent, kInk, 0.25f), 1.0f), IM_COL32(255, 255, 255, 255), p.font);
  constexpr int kSides = 48;
  for (int i = 0; i < kSides; ++i) {  // the ring, lit from the top left
    const float a0 = 6.2832f * float(i) / kSides, a1 = 6.2832f * float(i + 1) / kSides, in = r - 0.4f * s, out = r + 2.2f * s;
    const auto at = [&](float a, float rad) { return ImVec2(eye.x + std::cos(a) * rad, eye.y + std::sin(a) * rad); };
    const auto shade = [&](float a) {
      const float f = std::cos(a + 2.2f), g = std::cos(2 * (a + 2.2f));
      return p.C(Mix(Mix(dark, mid, 0.5f + 0.5f * f), light, std::clamp(0.75f * g * (f > 0 ? 1.0f : 0.5f), 0.0f, 1.0f)));
    };
    GradientQuad(draw, at(a0, in), at(a0, out), at(a1, out), at(a1, in), shade(a0), shade(a0), shade(a1), shade(a1));
  }

  // The level badge on the right, standing a little proud of the top edge.
  const float badge_r = h * 0.47f, reach = badge_r * level_badge::ExtentOf(b.level).side;
  const ImVec2 badge(b1.x - reach - 7 * s, b0.y + h / 2 - 3 * s);

  // The gamertag, in the scorer's name-tag colour (white without one, or for a near-black one), with their glow.
  const float tx = sx + 14 * s, tw = badge.x - reach - 8 * s - tx, in = (1 - Ease(t, 0.12f, 0.5f)) * -26 * s;
  const bool have_line = b.games >= 0;
  float size = 39;
  while (size > 17 && p.Size(b.gamertag, size).x > tw - 6 * s) size -= 1;
  const float room = foot - b0.y;
  const ImVec2 at(tx + in, b0.y + (room - size * s) / 2 + 0.5f * s);
  const float shown = Ease(t, 0.1f, 0.4f);
  // The tags' colours are made for white ice: they are lightened here until they read on the dark.
  const uint32_t name = style && Luma(style->color) >= 60 ? AtLeast(Mix(style->color, 0xFFFFFF, 0.2f), 135) : 0xFFFFFF;
  if (style && style->glow) {
    // A glowing tag is lit like a neon sign: the colour is in the halo, the letters are nearly white.
    draw->PushClipRect(b0, b1, true);
    p.Halo(b.gamertag, size, at, AtLeast(*style->glow, 105), shown, 0.5f + 0.5f * std::sin(t * 2.4f));
    draw->PopClipRect();
    p.Text(b.gamertag, size, at, 0xFFFFFF, AtLeast(Mix(name, 0xFFFFFF, 0.35f), 195), shown, false, 0);
  } else {
    p.Text(b.gamertag, size, at, Mix(name, 0xFFFFFF, 0.55f), Mix(name, 0x8090A8, name == 0xFFFFFF ? 0.38f : 0.12f), shown);
  }

  // The career line: goals first, in gold, jumping as this one counts.
  if (have_line) {
    const struct {
      const char* label;
      int value;
    } cells[] = {{"GOALS", b.goals}, {"ASSISTS", b.assists}, {"POINTS", b.points}, {"GAMES", b.games}};
    constexpr float kValue = 19, kLabel = 12.5f;
    std::string values[4];
    float wide = 0, value = kValue, label = kLabel, space = 12;
    for (int i = 0; i < 4; ++i) values[i] = std::to_string(std::max(cells[i].value, 0));
    for (; value > 11; value -= 0.5f, label = value * kLabel / kValue, space = std::max(6.0f, space - 1)) {
      wide = 0;
      for (int i = 0; i < 4; ++i) wide += p.Size(values[i], value).x + p.Size(cells[i].label, label).x + (4 + (i ? space : 0)) * s;
      if (wide <= tw + 4 * s) break;
    }
    float cx = tx - 4 * s;
    for (int i = 0; i < 4; ++i) {
      const float a = Ease(t, 0.25f + 0.07f * float(i), 0.6f + 0.07f * float(i));
      const float jump = i ? 0 : std::max(0.0f, std::sin(std::clamp((t - 0.7f) / 0.45f, 0.0f, 1.0f) * 3.1416f)) * 4;
      const float cy = foot + (strip - (value + jump) * s) / 2;
      p.Text(values[i], value + jump, ImVec2(cx + (p.Size(values[i], value).x - p.Size(values[i], value + jump).x) / 2, cy), i ? 0xFFFFFF : kGoldLight, i ? 0xFFFFFF : kGold, a, false, 0.6f);
      cx += p.Size(values[i], value).x + 4 * s;
      p.Text(cells[i].label, label, ImVec2(cx, foot + (strip - value * s) / 2 + (value - label) * 0.79f * s), 0xC3CCDA, 0xC3CCDA, a, false, 0.5f);
      cx += p.Size(cells[i].label, label).x + space * s;
    }
  }

  Frame(p, b0, b1, light, mid, dark, t);
  level_badge::Draw(draw, fonts.bold ? fonts.bold : ImGui::GetFont(), badge, badge_r, b.level, alpha, t);

  // --- The plate on top: GOAL in black on gold, then which one on dark glass, a light for each goal of a hat trick.
  const float ty = b0.y - 2.2f * s, goal_w = p.Size("GOAL", 23).x + 26 * s, k = (ty - y) * kLean;
  const std::string which = Ordinal(goals);
  const ImVec2 ws = p.Size(which, 16);
  constexpr float kPip = 8;
  const float which_w = ws.x + (24 + 3 * (kPip + 3)) * s, wx = x - 2.2f * s + goal_w;
  p.Plate(wx - 2 * s, wx + which_w, y + 2 * s, ty, hat_trick ? 0x8E1420 : 0x2A3040, hat_trick ? 0x4A0710 : 0x0C0F16, 0.97f);
  p.Plate(wx + which_w, wx + which_w + 2 * s, y + 2 * s, ty, light, mid, 1);
  p.Text(which, 16, ImVec2(wx + 8 * s, y + 2 * s + (ty - y - 2 * s - 16 * s) / 2), 0xFFFFFF, hat_trick ? kGoldLight : 0xC8D0DE, 1, true, 0.6f);
  for (int i = 0; i < 3; ++i) {
    const float px = wx + ws.x + (19 + float(i) * (kPip + 3)) * s, y0 = y + 7.5f * s, y1 = ty - 5 * s;
    const bool lit = i < goals;
    if (lit) Glow(draw, ImVec2(px + kPip / 2 * s, (y0 + y1) / 2), 10 * s, 10 * s, kGold, alpha * (i == std::min(goals, 3) - 1 ? 0.35f + 0.45f * beat : 0.3f));
    p.Plate(px, px + kPip * s, y0, y1, lit ? kGoldLight : 0x4A5262, lit ? kGold : 0x343B49, 1);
  }
  const float gx = x - 2.2f * s;
  p.Plate(gx, gx + goal_w, y, ty, kGold, kGold, 1, true);
  p.Plate(gx, gx + goal_w + (ty - y) * 0.55f * kLean, y, y + (ty - y) * 0.45f, 0xFFF0B0, kGold, 1, true);
  p.Plate(gx, gx + goal_w, ty - 3 * s, ty, kGold, kGoldDark, 0.55f, true);
  if (flash > 0) p.Plate(gx, gx + goal_w, y, ty, 0xFFFFFF, 0xFFFFFF, flash * 0.9f, true);
  p.Text("GOAL", 23, ImVec2(gx + 9 * s, y + (ty - y - 23 * s) / 2 - 0.3f * s), 0x16110A, 0x16110A, 1, true, 0);
  draw->AddLine(ImVec2(gx, y + 0.5f * s), ImVec2(gx + goal_w + k, y + 0.5f * s), p.C(0xFFFBE6), 1 * s);

  // The pointer down at the scorer, in the frame's metal.
  const float px = std::clamp(pointer_x, x + 24 * s, b1.x - 24 * s), py = b1.y + 2.2f * s;
  draw->AddTriangleFilled(ImVec2(px - 10 * s, py), ImVec2(px + 10 * s, py), ImVec2(px, py + 9 * s), p.C(dark));
  draw->AddTriangleFilled(ImVec2(px - 7 * s, py), ImVec2(px + 7 * s, py), ImVec2(px, py + 6 * s), p.C(hat_trick ? kGold : Mix(accent, 0xFFFFFF, 0.1f)));

  draw->PopClipRect();
}

}  // namespace nhl::ui
