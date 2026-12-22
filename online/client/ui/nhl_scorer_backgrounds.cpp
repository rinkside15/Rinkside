#include "online/client/ui/nhl_card_draw.h"
#include "online/client/ui/nhl_card_drops.h"
#include "online/client/ui/nhl_scorer_backgrounds.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>
#include <unordered_map>

#include <rex/logging.h>

#include "shared/renderer/core/nhl_settings.h"
#include "online/client/profile/account.h"
#include "online/client/lobby/lobby_pictures.h"
#include "online/client/profile/name_tags.h"

namespace nhl::ui::scorer_backgrounds {

ImU32 Color(uint32_t rgb, float alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(alpha, 0.0f, 1.0f) * 255));
}

uint32_t Mix(uint32_t rgb, uint32_t to, float t) {
  uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const float a = float((rgb >> shift) & 0xFF), b = float((to >> shift) & 0xFF);
    out |= uint32_t(std::lround(a + (b - a) * t)) << shift;
  }
  return out;
}

uint32_t MainColor(const uint8_t* rgba, size_t pixels) {
  // Hue buckets weighted by how vivid each pixel is; the heaviest bucket's average wins.
  constexpr int kBuckets = 12;
  double weight[kBuckets] = {}, sum[kBuckets][3] = {}, all[3] = {}, total = 0;
  for (size_t i = 0; i < pixels; ++i) {
    const uint8_t* p = rgba + 4 * i;
    if (p[3] < 128) continue;
    const float r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), chroma = mx - mn;
    for (int k = 0; k < 3; ++k) all[k] += p[k];
    total += 1;
    if (chroma < 0.12f || mx < 0.15f) continue;  // grey, black or white: no hue
    float hue = mx == r ? std::fmod((g - b) / chroma, 6.0f) : mx == g ? (b - r) / chroma + 2 : (r - g) / chroma + 4;
    if (hue < 0) hue += 6;
    const int bucket = std::min(kBuckets - 1, int(hue / 6 * kBuckets));
    const double w = chroma * mx;
    weight[bucket] += w;
    for (int k = 0; k < 3; ++k) sum[bucket][k] += w * p[k];
  }
  if (total == 0) return kNoPicture;
  int best = 0;
  for (int i = 1; i < kBuckets; ++i)
    if (weight[i] > weight[best]) best = i;
  uint32_t rgb = 0;
  // A picture with little colour keeps its average (a grey card for a grey picture).
  if (weight[best] < total * 0.02) {
    for (int k = 0; k < 3; ++k) rgb |= uint32_t(all[k] / total) << (16 - 8 * k);
  } else {
    for (int k = 0; k < 3; ++k) rgb |= uint32_t(std::clamp(sum[best][k] / weight[best], 0.0, 255.0)) << (16 - 8 * k);
  }
  // Under white text: not near-white, not near-black.
  const float luma = 0.299f * float(rgb >> 16) + 0.587f * float((rgb >> 8) & 0xFF) + 0.114f * float(rgb & 0xFF);
  if (luma > 170) rgb = Mix(rgb, 0x000000, (luma - 170) / luma + 0.1f);
  if (luma < 40) rgb = Mix(rgb, 0xFFFFFF, 0.25f);
  return rgb;
}

namespace {
constexpr uint32_t kNavy = 0x101B4A;

// Classic: navy into the main colour of the scorer's profile picture (blue without one), the centre-ice
// circle and its line behind the centrepiece's place, chevrons sliding by, a sheen crossing every four
// seconds. The one everybody has: quiet on purpose.
void Classic(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  const uint32_t lit = Mix(c.picture, kNavy, 0.25f), pale = Mix(c.picture, 0xFFFFFF, 0.55f);
  if (c.HasFocus()) s.d->AddRectFilledMultiColor(c.min, c.max, s.C(lit, 0.97f), s.C(kNavy, 0.97f), s.C(Mix(kNavy, 0, 0.3f), 0.97f), s.C(Mix(lit, 0, 0.35f), 0.97f));
  else s.d->AddRectFilledMultiColor(c.min, c.max, s.C(kNavy, 0.97f), s.C(lit, 0.97f), s.C(Mix(lit, 0, 0.35f), 0.97f), s.C(Mix(kNavy, 0, 0.3f), 0.97f));
  s.Bloom(0, 0, 96, 54, Mix(c.picture, 0xFFFFFF, 0.3f), 0.45f);
  for (int i = 0; i < 9; ++i) {  // chevrons, the brightest nearest the middle
    const float f = std::fmod(float(i) / 9 + t * 0.035f, 1.0f), x = s.Across(-0.1f + 1.2f * f), a = 0.16f * std::sin(f * 3.1416f);
    s.Shape({{x - 14, -37}, {x - 2, -37}, {x + 17, 0}, {x - 2, 37}, {x - 14, 37}, {x + 5, 0}}, 0xFFFFFF, a);
  }
  s.Box(-1.6f, -37, 1.6f, 37, pale, 0.30f), s.Circle(0, 0, 25, pale, 0.55f, 1.8f, 48), s.Circle(0, 0, 29, pale, 0.18f, 0.9f, 48);
  s.Ring(0, 0, 25, 25, t * 0.9f, t * 0.9f + 1.5f, 0xFFFFFF, 0.9f, 1.8f, 18);
  // Crossed sticks and a puck, in the pale colour.
  for (const float side : {-1.0f, 1.0f})
    s.Line(side * 13, -15, -side * 8.6f, 11, 0xFFFFFF, 0.92f, 2.3f), s.Shape({{-side * 7.4f, 9.6f}, {-side * 9.6f, 13.6f}, {-side * 17, 13}, {-side * 17, 9.8f}, {-side * 11, 9.8f}}, 0xFFFFFF, 0.92f);
  s.Oval(0, 13.4f, 4.4f, 2.4f, Mix(kNavy, 0, 0.4f), 1, 18), s.Oval(0, 12.2f, 4.4f, 2.1f, 0xFFFFFF, 0.95f, 18);
  const float sweep = s.Left() - 60 + (s.Right() - s.Left() + 120) * std::fmod(t / 4 + 0.55f, 1.0f);
  GradientQuad(s.d, s.P(sweep - 8, -37), s.P(sweep + 12, -37), s.P(sweep - 14, 37), s.P(sweep - 34, 37), s.C(0xFFFFFF, 0), s.C(0xFFFFFF, 0.28f), s.C(0xFFFFFF, 0.28f), s.C(0xFFFFFF, 0));
  GradientQuad(s.d, s.P(sweep + 12, -37), s.P(sweep + 22, -37), s.P(sweep - 4, 37), s.P(sweep - 14, 37), s.C(0xFFFFFF, 0.28f), s.C(0xFFFFFF, 0), s.C(0xFFFFFF, 0), s.C(0xFFFFFF, 0.28f));
  s.Fade(s.Left(), -37, s.Right(), -4, 0xFFFFFF, 0xFFFFFF, 0.12f, 0);
  s.Finish(Mix(kNavy, 0, 0.35f), 0.45f, 0xFFFFFF, 0.3f);
}

// Retro Arcade: a cabinet's screen in 1981. Rows of invaders march and drop, a skater at the bottom
// fires pucks at them, the nets take the hits, the score climbs; scanlines over it all.
void RetroArcade(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x05030F, 0x120A2E);
  s.Stars(50, 37, 0xBFC8FF);
  // Two kinds: a horned puck with teeth, a goalie mask on tentacles; two steps of each.
  static constexpr const char* kPuck[2][8] = {{"#......#", "##.##.##", "########", "#.####.#", "########", "#.#..#.#", "########", ".##..##."},
                                              {"#......#", "##.##.##", "########", "#.####.#", "########", "#.#..#.#", "########", "##....##"}};
  static constexpr const char* kMask[2][8] = {{"...#####...", "..#######..", ".##..#..##.", ".####.####.", "..#.#.#.#..", "..#######..", ".#..#.#..#.", "#..#...#..#"},
                                              {"...#####...", "..#######..", ".##..#..##.", ".####.####.", "..#.#.#.#..", "..#######..", "..#.#.#.#..", ".#.#...#.#."}};
  constexpr uint32_t kRows[] = {0xFF5AC8, 0x5AF0FF, 0xB6FF4A};
  const int beat = int(t * 2);
  const float march = 7 * PingPong(std::floor(t * 2) * 0.25f + 1);
  const int shots = int(t / 0.8f);
  const float shot = std::fmod(t, 0.8f) / 0.8f;
  const int aim = (shots * 5 + 2) % 7 - 3;  // the column being shot at
  const float hero = float(aim) * 17 + march;
  for (int r = 0; r < 3; ++r)
    for (int i = -3; i <= 3; ++i) {
      const float x = float(i) * 17 + march, y = -25 + 14 * float(r);
      if (r == 2 && i == aim && shot > 0.62f) {  // hit: a burst of pixels
        const float g = (shot - 0.62f) / 0.38f;
        for (int k = 0; k < 8; ++k) {
          const float an = 0.785f * float(k), rr = 3 + 7 * g;
          s.Box(x + std::cos(an) * rr - 0.9f, y + 4 + std::sin(an) * rr - 0.9f, x + std::cos(an) * rr + 0.9f, y + 4 + std::sin(an) * rr + 0.9f, 0xFFF04A, 1 - g * 0.6f);
        }
        continue;
      }
      const auto ink = [&](char) { return kRows[r]; };
      if (r == 0) Sprite(s, kPuck[beat % 2], x - 4.8f, y, 1.2f, ink);
      else Sprite(s, kMask[(beat + r) % 2], x - 6.6f, y, 1.2f, ink);
    }
  if (shot < 0.62f) s.Box(hero - 2, 24 - shot / 0.62f * 16, hero + 2, 25.8f - shot / 0.62f * 16, 0xFFFFFF);
  // The skater, in the same big pixels.
  static constexpr const char* kSkater[] = {"....RR.......", "...RRRR......", "...SSS.......", "..WWWWW......", ".WWWWWWS.....", "..WWWW..B....", "..KKKK...B...", ".KK..KK...B..", ".L....L...BBB"};
  const auto skin = [](char ch) -> uint32_t { return ch == 'R' ? 0xFF4A4A : ch == 'S' ? 0xFFD0A0 : ch == 'W' ? 0xFFFFFF : ch == 'K' ? 0x4A7AFF : ch == 'L' ? 0xC8D8F0 : 0xE0A050; };
  Sprite(s, kSkater, hero - 9, 24, 1.3f, skin);
  s.Box(s.Left(), 35.8f, s.Right(), 37, 0xFF3A6A);
  for (const float side : {-1.0f, 1.0f}) {  // cabinet dressing either side: a net each, the lives and the coin line
    s.Frame(side * 88 - 11, 20, side * 88 + 11, 37, 0xFF4A4A, 1, 2);
    for (int k = -1; k <= 1; ++k) s.Line(side * 88 + 5.5f * float(k), 21, side * 88 + 5.5f * float(k), 36, 0xFFFFFF, 0.5f, 0.8f), s.Line(side * 88 - 10, 28 + 4 * float(k), side * 88 + 10, 28 + 4 * float(k), 0xFFFFFF, 0.5f, 0.8f);
  }
  char score[24];
  std::snprintf(score, sizeof(score), "%05d", 9900 + 30 * shots);
  s.Text("SCORE", -95, -28, 8.6f, 0xFF5AC8), s.Text(score, -95, -18, 11, 0xFFFFFF), s.Text("HI", 95, -28, 8.6f, 0x5AF0FF), s.Text("19967", 95, -18, 11, 0xFFFFFF);
  if (std::fmod(t, 1.2f) < 0.8f) s.Text("INSERT PUCK", -96, 4, 8.4f, 0xFFF04A), s.Text("1 PLAYER", 96, 4, 8.4f, 0xFFF04A);
  for (float y = -37; y < 37; y += 3) s.Box(s.Left(), y, s.Right(), y + 1, 0x000000, 0.26f);
  s.Finish(0x05030F, 0.6f, 0xFF5AC8, 0.7f);
}

// A lit glass tube along `pts` (screen points): the light it throws falling off evenly to `reach`, the coloured
// glass, the white gas. `on` 0 is the unlit glass. At most 64 points.
void Tube(ImDrawList* d, const ImVec2* pts, int n, bool closed, float width, float reach, uint32_t rgb, float alpha, float on) {
  ImVec2 out[64];
  for (int i = 0; i < n; ++i) {  // each point's way out, halfway between its two pieces', so the light has no seams
    const ImVec2 a = pts[closed ? (i + n - 1) % n : std::max(i - 1, 0)], b = pts[closed ? (i + 1) % n : std::min(i + 1, n - 1)];
    const float x = b.x - a.x, y = b.y - a.y, len = std::max(std::sqrt(x * x + y * y), 0.001f);
    out[i] = ImVec2(-y / len, x / len);
  }
  const ImU32 lit = Color(rgb, alpha * 0.34f * on), off = Color(rgb, 0);
  for (int i = 0; i < (closed ? n : n - 1); ++i) {
    const int j = (i + 1) % n;
    for (const float side : {-reach, reach})
      GradientQuad(d, pts[i], pts[j], ImVec2(pts[j].x + out[j].x * side, pts[j].y + out[j].y * side),
                   ImVec2(pts[i].x + out[i].x * side, pts[i].y + out[i].y * side), lit, lit, off, off);
  }
  const ImDrawFlags shut = closed ? ImDrawFlags_Closed : 0;
  d->AddPolyline(pts, n, Color(Mix(0x2A2C33, rgb, 0.15f + 0.85f * on), alpha), shut, width);
  d->AddPolyline(pts, n, Color(Mix(0x3A3D46, 0xFFFFFF, on), alpha * (0.35f + 0.6f * on)), shut, width * 0.38f);
}

// Neon: a rink's markings in glass tube on a black wall, nothing else. Larger than the card, so it runs off every edge.
// The light travels out from centre ice; now and then the right blue line's transformer cuts out.
void Neon(const Canvas& c) {
  const Scene s(c);
  s.Sky(0x0A0A0D, 0x0A0A0D);
  constexpr uint32_t kRed = 0xFF2436, kBlue = 0x2A62FF;
  const float bad = std::fmod(s.t, 5.3f) < 0.5f && Hash(int(s.t * 22), 611) > 0.45f ? 0.05f : 1.0f;
  const auto level = [&](float x) { return 0.76f + 0.24f * std::sin(s.t * 1.9f - std::abs(x) * 0.028f); };
  const auto straight = [&](float x, uint32_t rgb, float on) {
    const ImVec2 pts[2] = {s.P(x, -42), s.P(x, 42)};
    Tube(s.d, pts, 2, false, 2.2f * s.u, 15 * s.u, rgb, c.alpha, on);
  };
  const auto round = [&](float x, float r, uint32_t rgb, float on) {
    ImVec2 pts[60];
    for (int i = 0; i < 60; ++i) pts[i] = s.P(x + std::cos(6.2832f * float(i) / 60) * r, std::sin(6.2832f * float(i) / 60) * r);
    Tube(s.d, pts, 60, true, 2.2f * s.u, 15 * s.u, rgb, c.alpha, on);
  };
  const auto spot = [&](float x, uint32_t rgb, float on) {
    s.Bloom(x, 0, 15, 15, rgb, 0.4f * on);
    s.Dot(x, 0, 3.2f, rgb, 0.3f + 0.7f * on, 20), s.Dot(x, 0, 1.7f, 0xFFFFFF, 0.3f + 0.65f * on, 16);
  };
  straight(0, kRed, level(0));
  round(0, 27, kBlue, level(27));
  for (const float side : {-1.0f, 1.0f}) {
    straight(side * 64, kBlue, level(64) * (side > 0 ? bad : 1.0f));
    round(side * 132, 31, kRed, level(132));
    spot(side * 132, kRed, level(132));
    straight(side * 200, kRed, level(200));
  }
  s.Finish(0x060608, 0.6f, 0x3A3D46, 0.8f);
}

// Frozen Pond: shinny by moonlight. Pines and a lit cabin on the far bank, a homemade net, skate-cut ice with
// the moon in it, snow coming down.
void FrozenPond(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x0C1C42, 0x2A5288, 0x7FA8D0, 0.62f);
  s.Stars(44, 0);
  s.Bloom(-34, -21, 40, 34, 0xDCEBFF, 0.5f), s.Dot(-34, -21, 9.5f, 0xFBF6E2, 1, 32), s.Dot(-37, -23, 2, 0xE0DAC0, 1, 10), s.Dot(-31, -18, 1.5f, 0xE0DAC0, 1, 10);
  s.Shape({{-170, 12}, {-130, -7}, {-98, 4}, {-60, -12}, {-22, 5}, {24, -14}, {62, 3}, {104, -11}, {150, 6}, {190, -4}, {190, 14}, {-170, 14}}, 0x3E6796, 0.8f);
  for (int i = 0; i < 20; ++i) {  // pines on the bank
    const float x = s.Across((float(i) + 0.6f * Hash(i, 31)) / 19), h = 17 + 15 * Hash(i, 32), base = 12;
    if (x > 17 && x < 56) continue;
    for (int k = 0; k < 3; ++k) {
      const float top = base - h + float(k) * h * 0.26f, w = h * (0.14f + 0.07f * float(k));
      s.Tri({x, top}, {x + w, top + h * 0.42f}, {x - w, top + h * 0.42f}, 0x12304A), s.Tri({x, top}, {x + w * 0.5f, top + h * 0.21f}, {x - w * 0.62f, top + h * 0.24f}, 0xDCEBFA, 0.9f);
    }
  }
  // The cabin: snow on the roof, a window, smoke.
  s.Box(24, -3, 48, 12, 0x5A3828), s.Box(24, 1, 48, 1.8f, 0x432818), s.Box(24, 6, 48, 6.8f, 0x432818), s.Shape({{20, -2}, {30, -14}, {44, -14}, {52, -2}}, 0xF2F8FF), s.Box(41, -20, 45, -10, 0x6E4A3A), s.Box(40.4f, -21, 45.6f, -18.6f, 0xF2F8FF);
  s.Bloom(31, 4, 20, 14, 0xFFC25A, 0.55f), s.Box(28, 1, 35, 7.4f, 0xFFDC8A), s.Line(31.5f, 1, 31.5f, 7.4f, 0x5A3828, 1, 0.8f), s.Box(39, 2, 45, 12, 0x3A2014);
  for (int i = 0; i < 5; ++i) {
    const float f = std::fmod(t * 0.22f + float(i) / 5, 1.0f);
    s.Bloom(43 + 11 * f + 2 * std::sin(t + f * 6), -21 - 18 * f, 4 + 7 * f, 3 + 5 * f, 0xDCE6F4, 0.6f * (1 - f));
  }
  s.Wave(11, 1.6f, 60, 0, 0xF0F7FF, 0xB8D2EC);
  s.Floor(17, 0x8FBCE0, 0x3A6EA4), s.Line(s.Left(), 17, s.Right(), 17, 0xFFFFFF, 0.7f, 0.8f);
  for (int i = 0; i < 6; ++i) s.Oval(-34 + 1.6f * std::sin(t * 1.2f + float(i)), 19.5f + 3 * float(i), 10 - 1.1f * float(i), 0.9f, 0xFFF8DC, 0.6f, 14);  // the moon on it
  for (int i = 0; i < 18; ++i) {  // skate cuts
    const float x = s.Across(Hash(i, 33)), y = 19 + 17 * Hash(i, 34), l = 9 + 16 * Hash(i, 35), b = 2.4f * (Hash(i, 36) - 0.5f);
    s.Curve({x, y}, {x + l * 0.3f, y + b}, {x + l * 0.7f, y + b}, {x + l, y - b}, 0xFFFFFF, 0.5f, 0.6f, 6);
  }
  // The net, a stick left against it, the puck.
  s.Shape({{-17, 8}, {15, 8}, {19, 30}, {-21, 30}}, 0x1A3A62, 0.35f);
  for (int i = 1; i < 9; ++i) s.Line(-17 + 3.6f * float(i), 8, -21 + 4.44f * float(i), 29, 0xFFFFFF, 0.65f, 0.6f);
  for (int i = 1; i < 6; ++i) s.Line(-17 - 0.7f * float(i), 8 + 3.7f * float(i), 15 + 0.7f * float(i), 8 + 3.7f * float(i), 0xFFFFFF, 0.65f, 0.6f);
  s.Line(-17, 8, -21, 30, 0xE0283A, 1, 2.6f), s.Line(15, 8, 19, 30, 0xE0283A, 1, 2.6f), s.Line(-18, 7.6f, 16, 7.6f, 0xE0283A, 1, 2.8f), s.Oval(-1, 6.6f, 17, 1.5f, 0xFFFFFF, 1, 20);
  s.Line(31, 5, 21, 30, 0xC98A4B, 1, 1.7f), s.Shape({{22, 28}, {20.4f, 32.6f}, {9, 32.4f}, {9, 30}, {18, 29.6f}}, 0x20242E), s.Oval(3, 33, 3.6f, 1.5f, 0x0A1018, 1, 16);
  for (int i = 0; i < 42; ++i) {
    const ImVec2 p = s.Falling(i, 12, 6, 37);
    s.Dot(p.x, p.y, 0.5f + 0.8f * Hash(i, 38), 0xFFFFFF, 0.9f, 6);
  }
  s.Finish(0x0C1C42, 0.55f, 0xDDEEFF, 0.4f);
}

// Broadcast: the colour bars a station sends before the picture (SMPTE's, in their real proportions and colours), on a set
// that can't quite hold them: a band of bad tracking climbs the picture, tearing the lines it passes sideways.
void Broadcast(const Canvas& c) {
  const Scene s(c);
  constexpr uint32_t kBars[7] = {0xB4B4B4, 0xB4B410, 0x10B4B4, 0x10B410, 0xB410B4, 0xB41010, 0x1010B4};
  constexpr uint32_t kUnder[7] = {0x1010B4, 0x101010, 0xB410B4, 0x101010, 0x10B4B4, 0x101010, 0xB4B4B4};
  constexpr float kBar = 26;  // units a bar: seven are the picture, centred; the card's ends repeat the outer ones' order
  const float band = 52 - std::fmod(s.t * 21, 104.0f);
  constexpr int kRows = 37;
  const auto shift = [&](float y) {
    const float in = std::max(0.0f, 1 - std::abs(y - band) / 9);
    const float wobble = 0.5f * std::sin(s.t * 2.1f + y * 0.12f);
    return wobble + in * in * (15 + 9 * Hash(int(y * 3) + 97 * int(s.t * 24), 621));
  };
  for (int r = 0; r < kRows;) {
    const float y0 = -37 + 2 * float(r), dx = shift(y0);
    // Rows that sit still together are one box.
    int e = r + 1;
    const int part = y0 < 13 ? 0 : y0 < 19 ? 1 : 2;
    while (e < kRows && (-37 + 2 * float(e) < 13 ? 0 : -37 + 2 * float(e) < 19 ? 1 : 2) == part && std::abs(shift(-37 + 2 * float(e)) - dx) < 0.35f) ++e;
    const float y1 = -37 + 2 * float(e);
    if (part < 2) {
      const int first = int(std::floor((s.Left() - dx) / kBar - 0.5f)), last = int(std::ceil((s.Right() - dx) / kBar + 0.5f));
      for (int i = first; i <= last; ++i) {
        const int k = ((i + 3) % 7 + 7) % 7;
        s.Box((float(i) - 0.5f) * kBar + dx, y0, (float(i) + 0.5f) * kBar + dx, y1, part ? kUnder[k] : kBars[k]);
      }
    } else {  // -I, white, +Q, black, and the three near-blacks a set's brightness is set by
      s.Box(s.Left(), y0, s.Right(), y1, 0x101010);
      constexpr float kWide = kBar * 1.25f;
      const float x = -3.5f * kBar + dx;
      s.Box(x, y0, x + kWide, y1, 0x10466A), s.Box(x + kWide, y0, x + 2 * kWide, y1, 0xEBEBEB), s.Box(x + 2 * kWide, y0, x + 3 * kWide, y1, 0x481076);
      for (int i = 0; i < 3; ++i)
        s.Box(x + 5 * kBar + float(i) * kBar / 3, y0, x + 5 * kBar + float(i + 1) * kBar / 3, y1, i == 0 ? 0x050505 : i == 1 ? 0x101010 : 0x1E1E1E);
    }
    r = e;
  }
  // The band's snow: short bright and black dashes, new each field.
  const int field = int(s.t * 24);
  for (int i = 0; i < 46; ++i) {
    const float x = s.Left() + (s.Right() - s.Left()) * Hash(i + field * 53, 622), y = band + 9 * (Hash(i + field * 53, 623) - 0.5f);
    s.Box(x, y, x + 3 + 12 * Hash(i + field * 53, 624), y + 0.8f, i % 3 ? 0xF2F2F2 : 0x080808, 0.85f);
  }
  for (float y = -37; y < 37; y += 2) s.Box(s.Left(), y, s.Right(), y + 0.7f, 0x000000, 0.13f);  // the lines
  s.Finish(0x08080A, 0.8f, 0x101010, 0.9f);
}

// Zamboni: the machine from straight above, mid-lane, in four flat colours. Ahead of it the ice is white with the period's
// skate cuts; behind it, and in the lane it did before, it is wet and dark. The rink's lines go by beneath.
void Zamboni(const Canvas& c) {
  const Scene s(c);
  constexpr uint32_t kDry = 0xE6EBEE, kWet = 0xA9BCC8, kWetter = 0x9BB0BE, kInk = 0x17212B, kPaint = 0x1F4E8C, kSteel = 0x76828C;
  constexpr float kLane = 17;  // half the lane's width
  const float gone = s.t * 15;  // how far it has driven
  s.Sky(kDry, kDry);
  // The cuts, only where it hasn't been: long shallow arcs, some doubled as a hockey stop leaves them.
  constexpr float kPatch = 34;
  for (int i = int(std::floor((s.Left() + gone) / kPatch)) - 1; float(i) * kPatch - gone < s.Right(); ++i)
    for (int k = 0; k < 6; ++k) {
      const int id = i * 6 + k + 4000;
      const float x = (float(i) + Hash(id, 631)) * kPatch - gone, y = -16 + 54 * Hash(id, 632), len = 10 + 26 * Hash(id, 633);
      const float rise = 16 * (Hash(id, 634) - 0.5f), bow = 7 * (Hash(id, 635) - 0.5f);
      for (int two = 0; two < (k == 0 ? 3 : 1); ++two)
        s.Curve({x, y + 1.4f * float(two)}, {x + len * 0.3f, y + bow + 1.4f * float(two)}, {x + len * 0.7f, y + rise + bow + 1.4f * float(two)},
                {x + len, y + rise + 1.4f * float(two)}, 0xB4C0C8, 0.9f, 0.45f, 6);
    }
  s.Box(s.Left(), -37, s.Right(), -kLane + 2, kWet);  // the lane before, and this one as far as the towel
  s.Box(s.Left(), -kLane, -33, kLane, kWetter);
  s.Box(s.Left(), -kLane, -33, -kLane + 2, 0x8CA3B2);  // where the two overlap
  // Lines and a circle under the ice, dulled by the water.
  constexpr float kLap = 300;
  const auto painted = [&](float at, float half, uint32_t dry, uint32_t wet) {
    float x = std::fmod(at - gone, kLap);
    if (x < -kLap / 2) x += kLap;
    s.Box(x - half, -37, x + half, 37, dry);
    s.Box(x - half, -37, x + half, -kLane + 2, wet);
    if (x - half < -33) s.Box(x - half, -kLane, std::min(x + half, -33.0f), kLane, wet);
  };
  painted(60, 3.4f, 0xC23A44, 0xA04A58), painted(170, 3.4f, 0x2F62AE, 0x44699C), painted(250, 3.4f, 0x2F62AE, 0x44699C);
  // Its shadow: one hard shape, the lights being high on one side.
  s.Shape({{-34, -10}, {37, -10}, {42, -3}, {42, 20}, {-28, 20}, {-34, 14}}, kInk, 0.28f);
  // The conditioner and its towel, wider than the machine, and the lane's wet edge.
  s.Box(-36, -kLane, -32.5f, kLane, 0x5E7382);
  s.Box(-33, -kLane + 0.5f, -24, kLane - 0.5f, kSteel), s.Box(-33, -kLane + 0.5f, -31.4f, kLane - 0.5f, kInk);
  s.Box(-29.5f, -9, -26, 9, kInk);
  for (const float x : {-15.0f, 20.0f})  // tyres
    for (const float y : {-1.0f, 1.0f}) s.Box(x - 5.5f, y < 0 ? -15.5f : 11.5f, x + 5.5f, y < 0 ? -11.5f : 15.5f, kInk, 1, 1);
  s.Box(-25, -13, 38, 13, kPaint, 1, 1.5f);
  // The snow tank: a white lid in two leaves, its hinge and handles.
  s.Box(-1, -11, 34, 11, 0xF4F6F6, 1, 0.8f), s.Box(-1, 0.5f, 34, 11, 0xDCE2E6, 1, 0.8f);
  s.Box(-1, -0.4f, 34, 0.4f, kInk);
  for (const float x : {7.0f, 25.0f}) s.Box(x, -2.2f, x + 3, 2.2f, kSteel);
  s.Box(35.5f, -10, 37, -6, 0xF6E3A1), s.Box(35.5f, 6, 37, 10, 0xF6E3A1);  // headlamps
  // The auger's pipe up one side, the driver's well: seat, wheel, and whoever has the late shift.
  s.Box(-22, -11, 30, -9.6f, kSteel);
  s.Box(-23, -8, -3, 9, kInk, 1, 1);
  const float look = 0.25f * std::sin(s.t * 0.9f), hand = 1.1f * std::sin(s.t * 1.7f);
  s.Circle(-6.5f, 0.5f, 3.6f, kSteel, 1, 0.9f, 20);
  s.Line(-14, -4.5f, -7.5f, -2.8f + hand, 0x8C2F2B, 1, 2.8f), s.Line(-14, 5.5f, -7.5f, 3.8f + hand, 0x8C2F2B, 1, 2.8f);
  s.Tilted(-15, 0.5f, 3.6f, 7.2f, 0, 0xA83A34, 1, 18);
  s.ShapeAt({{0, -3}, {5.4f, -2.2f}, {6, 0}, {5.4f, 2.2f}, {0, 3}}, -14.5f, 0.5f, 1, look, 1, 0xC9CED2);  // the cap's peak
  s.Dot(-14.5f, 0.5f, 3.5f, 0xE9ECEE, 1, 18), s.Dot(-14.5f, 0.5f, 0.7f, kSteel, 1, 8);
  s.Finish(0x101A24, 0.72f, kInk, 0.6f);
}

// Tournament Champion: royal purple into gold, light rays turning behind a gold cup on the right
// (a glint sweeping it, sparkles twinkling round it), confetti falling, a gold edge with a bright
// spot running round it.
void TournamentChampion(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  // Deep purple to warm gold, the gold toward the cup.
  const Scene sc(c);
  const bool left = c.HasFocus();
  const ImU32 cool = Color(0x150F2E, c.alpha * 0.96f), cool2 = Color(0x0E0A20, c.alpha * 0.96f);
  const ImU32 warm = Color(0x6A4C12, c.alpha * 0.96f), warm2 = Color(0x4A350C, c.alpha * 0.96f);
  d->AddRectFilledMultiColor(c.min, c.max, left ? warm : cool, left ? cool : warm, left ? cool2 : warm2,
                             left ? warm2 : cool2);
  if (c.bare) sc.Sky(0x150F2E, 0x5A3E10);
  d->PushClipRect(c.min, c.max, true);
  // The cup: on the right of the scorer card; in the focus (the lobby card's picture square).
  const ImVec2 cup = left ? ImVec2((c.focus_min.x + c.focus_max.x) / 2, (c.focus_min.y + c.focus_max.y) / 2 - 2 * s)
                          : ImVec2(sc.st.fx, c.min.y + h * 0.50f);
  const float u = left ? (c.focus_max.y - c.focus_min.y) / 74.0f : h / 74.0f;
  // A warm glow behind it, then rays turning slowly, each fading out from the cup.
  Glow(d, cup, 60 * u, 42 * u, 0xFFD36A, c.alpha * 0.30f);
  for (int i = 0; i < 12; ++i) {
    const float a = 6.2832f * float(i) / 12 + float(c.time) * 0.15f, spread = 0.10f, len = std::max(w, h) * 0.55f;
    GradientTriangle(d, cup, ImVec2(cup.x + std::cos(a - spread) * len, cup.y + std::sin(a - spread) * len),
                     ImVec2(cup.x + std::cos(a + spread) * len, cup.y + std::sin(a + spread) * len),
                     Color(0xFFE08A, c.alpha * 0.16f), Color(0xFFE08A, 0));
  }
  // Spotlights from the rafters, swaying; a podium's glow; a laurel either side of the cup.
  for (int i = 0; i < 4; ++i) {
    const float x = -84 + 56 * float(i), to = x * 0.25f + 26 * std::sin(sc.t * 0.7f + float(i) * 1.9f);
    GradientTriangle(d, sc.P(x, -44), sc.P(to - 15, 40), sc.P(to + 15, 40), sc.C(0xFFF3C4, 0.42f), sc.C(0xFFF3C4, 0));
  }
  sc.Oval(0, 33, 44, 5.4f, 0x8A6418, 0.9f, 32), sc.Oval(0, 31.6f, 44, 5, 0xD8A83A, 1, 32), sc.Oval(0, 31, 38, 3.8f, 0x3A2A5A, 1, 32);
  for (const float side : {-1.0f, 1.0f}) {
    sc.Curve({side * 12, 29}, {side * 40, 24}, {side * 44, -6}, {side * 30, -25}, 0x8A6418, 1, 1.3f, 16);
    for (int i = 0; i < 9; ++i) {
      const float f = float(i) / 8, an = 1.25f - 2.0f * f, x = side * (11 + 26 * std::cos(an)), y = 1 + 27 * std::sin(an), sway = 0.07f * std::sin(sc.t * 1.5f + float(i));
      sc.Tilted(x + side * 3.4f, y - 1, 5, 1.9f, side * (-0.5f - 0.5f * f + sway), i % 2 ? 0xE5B53A : 0xFFE58A, 1, 12);
      sc.Tilted(x - side * 2.6f, y - 2.6f, 4.4f, 1.7f, side * (-1.9f - 0.4f * f + sway), i % 2 ? 0xC8962A : 0xE5B53A, 1, 12);
    }
  }
  // The cup, drawn solid in metallic gold: a tapered bowl with a lit left side and a shaded
  // right side, an open rim, curled handles, a knotted stem, a two-tier base with a plaque.
  constexpr uint32_t kLight = 0xFFE58A, kMid = 0xE5B53A, kDark = 0xA9791E, kDeep = 0x6E4A0E;
  const auto gold = [&](uint32_t rgb, float a = 1.0f) { return Color(rgb, c.alpha * a); };
  const auto ellipse = [&](ImVec2 at, float rx, float ry, ImU32 col) {
    ImVec2 pts[24];
    for (int i = 0; i < 24; ++i) {
      const float a = 6.2832f * float(i) / 24;
      pts[i] = ImVec2(at.x + std::cos(a) * rx, at.y + std::sin(a) * ry);
    }
    d->AddConvexPolyFilled(pts, 24, col);
  };
  // Bowl: half-width at depth t (0 rim .. 1 bottom), y from -22u to -2u.
  const float rim_y = cup.y - 22 * u, bowl_h = 20 * u;
  const auto half = [&](float t) { return 16 * u * (1.0f - 0.68f * std::pow(t, 1.7f)); };
  ellipse(ImVec2(cup.x + 1 * u, cup.y + 25 * u), 17 * u, 3 * u, Color(0x000000, c.alpha * 0.35f));
  // Handles: thick curls behind the bowl, a light line along their top.
  for (int side = -1; side <= 1; side += 2) {
    const float sx = float(side);
    const ImVec2 p0(cup.x + sx * 14 * u, rim_y + 3 * u), p1(cup.x + sx * 27 * u, rim_y + 1 * u),
        p2(cup.x + sx * 25 * u, rim_y + 15 * u), p3(cup.x + sx * 7 * u, rim_y + 17 * u);
    d->AddBezierCubic(p0, p1, p2, p3, gold(kDeep), 4.2f * u, 20);
    d->AddBezierCubic(p0, p1, p2, p3, gold(side < 0 ? kMid : kDark), 2.8f * u, 20);
    d->AddBezierCubic(ImVec2(p0.x, p0.y - 0.6f * u), ImVec2(p1.x, p1.y - 0.8f * u), ImVec2(p2.x - sx * u, p2.y - u),
                      ImVec2(p3.x, p3.y - 0.6f * u), gold(kLight, side < 0 ? 0.8f : 0.35f), 0.9f * u, 20);
  }
  // Bowl: the body, a shaded right band and a lit left band, each one shape following the
  // bowl's curve (from `from` to `to` of the half-width), so it reads round.
  constexpr int kSlices = 20;
  const auto band = [&](float from, float to, ImU32 col) {
    ImVec2 pts[2 * (kSlices + 1)];
    for (int i = 0; i <= kSlices; ++i) {
      const float tt = float(i) / kSlices, y = rim_y + bowl_h * tt, hw = half(tt);
      pts[i] = ImVec2(cup.x + hw * to, y);
      pts[2 * kSlices + 1 - i] = ImVec2(cup.x + hw * from, y);
    }
    d->AddConcavePolyFilled(pts, 2 * (kSlices + 1), col);
  };
  band(-1.0f, 1.0f, gold(kMid));
  band(0.45f, 1.0f, gold(kDark));
  band(-0.72f, -0.38f, gold(kLight, 0.9f));  // Rim: a lip and the dark opening.
  ellipse(ImVec2(cup.x, rim_y), 16.5f * u, 3.4f * u, gold(kLight));
  ellipse(ImVec2(cup.x, rim_y + 0.4f * u), 14 * u, 2.3f * u, gold(kDeep));
  // A band round the bowl.
  const float band_t = 0.55f, band_y = rim_y + bowl_h * band_t, band_h = half(band_t);
  d->AddLine(ImVec2(cup.x - band_h, band_y), ImVec2(cup.x + band_h, band_y), gold(kDeep, 0.8f), 1.2f * u);
  d->AddLine(ImVec2(cup.x - band_h, band_y + 1.2f * u), ImVec2(cup.x + band_h * 0.4f, band_y + 1.2f * u),
             gold(kLight, 0.6f), 0.8f * u);
  // Stem with a knot.
  const float stem_y = rim_y + bowl_h;
  d->AddQuadFilled(ImVec2(cup.x - 3 * u, stem_y), ImVec2(cup.x + 3 * u, stem_y), ImVec2(cup.x + 2 * u, stem_y + 8 * u),
                   ImVec2(cup.x - 2 * u, stem_y + 8 * u), gold(kDark));
  ellipse(ImVec2(cup.x, stem_y + 4 * u), 5 * u, 2 * u, gold(kMid));
  ellipse(ImVec2(cup.x - 1.5f * u, stem_y + 3.5f * u), 2 * u, 0.8f * u, gold(kLight, 0.8f));
  // Base: a narrow tier on a wide one, lit top edges, a dark plaque with a star.
  const float t1y = stem_y + 8 * u;
  d->AddRectFilledMultiColor(ImVec2(cup.x - 10 * u, t1y), ImVec2(cup.x + 10 * u, t1y + 6 * u), gold(kMid), gold(kDark),
                             gold(kDark), gold(kMid));
  d->AddLine(ImVec2(cup.x - 10 * u, t1y), ImVec2(cup.x + 10 * u, t1y), gold(kLight), 1.0f * u);
  const float t2y = t1y + 6 * u;
  d->AddRectFilledMultiColor(ImVec2(cup.x - 15 * u, t2y), ImVec2(cup.x + 15 * u, t2y + 8 * u), gold(kMid), gold(kDark),
                             gold(kDeep), gold(kDark));
  d->AddLine(ImVec2(cup.x - 15 * u, t2y), ImVec2(cup.x + 15 * u, t2y), gold(kLight), 1.0f * u);
  d->AddRectFilled(ImVec2(cup.x - 7 * u, t2y + 2 * u), ImVec2(cup.x + 7 * u, t2y + 6.5f * u), gold(kDeep), 0.8f * u);
  {
    const ImVec2 st(cup.x, t2y + 4.25f * u);
    ImVec2 star[10];
    for (int i = 0; i < 10; ++i) {
      const float a = -1.5708f + 3.14159f * float(i) / 5, r = (i % 2 ? 0.8f : 1.9f) * u;
      star[i] = ImVec2(st.x + std::cos(a) * r, st.y + std::sin(a) * r);
    }
    d->AddConcavePolyFilled(star, 10, gold(kLight));
  }
  // A glint sweeping across the bowl every 2 s, cut to its shape slice by slice.
  const float glint = std::fmod(float(c.time), 2.0f) / 0.6f;
  if (glint < 1.0f) {
    const float g0 = cup.x - 24 * u + 48 * u * glint;
    for (int i = 0; i < kSlices; ++i) {
      const float t = (float(i) + 0.5f) / kSlices, y0 = rim_y + bowl_h * float(i) / kSlices;
      const float slant = (t - 0.5f) * -10 * u, lo = std::max(g0 + slant, cup.x - half(t)),
                  hi = std::min(g0 + slant + 5 * u, cup.x + half(t));
      if (hi > lo)
        d->AddRectFilled(ImVec2(lo, y0), ImVec2(hi, y0 + bowl_h / kSlices + 0.5f), Color(0xFFFFFF, c.alpha * 0.5f));
    }
  }
  // Sparkles twinkling around the cup: four-point stars that grow and fade out of step.
  for (int i = 0; i < 6; ++i) {
    const float phase = std::fmod(float(c.time) * 0.9f + Hash(i, 20), 1.0f);
    const float size = std::sin(phase * 3.14159f) * (3 + 3 * Hash(i, 21)) * u;
    const float ang = 6.2832f * Hash(i, 22), dist = (24 + 12 * Hash(i, 23)) * u;
    const ImVec2 p(cup.x + std::cos(ang) * dist, cup.y - 4 * u + std::sin(ang) * dist * 0.8f);
    const ImU32 col = Color(0xFFF6D0, c.alpha * 0.9f);
    d->AddQuadFilled(ImVec2(p.x, p.y - size), ImVec2(p.x + size * 0.25f, p.y), ImVec2(p.x, p.y + size),
                     ImVec2(p.x - size * 0.25f, p.y), col);
    d->AddQuadFilled(ImVec2(p.x - size, p.y), ImVec2(p.x, p.y - size * 0.25f), ImVec2(p.x + size, p.y),
                     ImVec2(p.x, p.y + size * 0.25f), col);
  }
  // Confetti.
  constexpr uint32_t kConfetti[] = {0xFFD54A, 0xFFFFFF, 0xF26A21, 0x6FD3FF, 0xFF5C8A};
  for (int i = 0; i < 34; ++i) {
    // Over the right of the scorer card; around the cup on a card with a focus (off the text).
    const float fx = c.HasFocus() ? c.focus_min.x - 12 * s + (c.focus_max.x - c.focus_min.x + 24 * s) * Hash(i, 15)
                                  : sc.st.x0 + (sc.st.x1 - sc.st.x0) * Hash(i, 15);
    const float fy = c.min.y - 6 * s + std::fmod(h * Hash(i, 16) + float(c.time) * (14 + 14 * Hash(i, 17)) * s, h + 12 * s);
    const float a = float(c.time) * (2 + 3 * Hash(i, 18)) + 6.2832f * Hash(i, 19);
    const float hw = 2.6f * s, hh = 1.2f * s * (0.3f + 0.7f * std::fabs(std::sin(a * 1.7f)));
    const float ca = std::cos(a), sa = std::sin(a);
    const auto pt = [&](float px, float py) { return ImVec2(fx + px * ca - py * sa, fy + px * sa + py * ca); };
    d->AddQuadFilled(pt(-hw, -hh), pt(hw, -hh), pt(hw, hh), pt(-hw, hh),
                     Color(kConfetti[i % 5], c.alpha * 0.9f));
  }
  Scrim(c, 0x0E0A20, 0.45f);
  d->PopClipRect();
  Edge(c, 0xE8B93A, 0.8f);
  // A bright spot running around the gold edge every 3 s.
  const float per = 2 * (w + h), run = std::fmod(float(c.time) / 3.0f, 1.0f) * per, len = 60 * s;
  const auto along = [&](float d0) {
    d0 = std::fmod(d0 + per, per);
    if (d0 < w) return ImVec2(c.min.x + d0, c.min.y);
    if (d0 < w + h) return ImVec2(c.max.x, c.min.y + d0 - w);
    if (d0 < 2 * w + h) return ImVec2(c.max.x - (d0 - w - h), c.max.y);
    return ImVec2(c.min.x, c.max.y - (d0 - 2 * w - h));
  };
  for (int i = 0; i < 12; ++i) {
    const float f0 = float(i) / 12, f1 = float(i + 1) / 12;
    d->AddLine(along(run - len * f0), along(run - len * f1), Color(0xFFF3C4, c.alpha * (1 - f0)), 2.0f * s);
  }
}

// Frutiger Aero, after the mid-2000s stock art and Windows 7: a sky from deep cobalt down to a
// white haze at the horizon, a glass globe with a turning grid and orbits (a light running round
// each), a lens flare of hexagons, a glossy green shore over bright water, bubbles rising.
void FrutigerAero(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), u = st.u, a = c.alpha * 0.97f;
  const bool focus = c.HasFocus();
  const float mid = c.min.y + h * 0.42f, horizon = c.min.y + h * 0.80f;
  VGradient(d, c.min, ImVec2(c.max.x, mid), Color(0x0A3C9E, a), Color(0x2B8DE0, a));
  VGradient(d, ImVec2(c.min.x, mid), ImVec2(c.max.x, horizon), Color(0x2B8DE0, a), Color(0xBFEFFF, a));
  VGradient(d, ImVec2(c.min.x, horizon), c.max, Color(0x8FE0F8, a), Color(0x1A78C2, a));
  d->PushClipRect(c.min, c.max, true);
  // The sun: a white flare at the top edge, a horizontal streak through it.
  const float gr = focus ? (c.focus_max.y - c.focus_min.y) * 0.34f : 25 * u;
  const ImVec2 g(st.fx, focus ? st.cy - 4 * u : c.min.y + h * 0.42f);
  const ImVec2 sun(g.x + gr * 1.15f, c.min.y + 3 * u);
  Glow(d, sun, 60 * u, 34 * u, 0xFFFFFF, c.alpha * 0.55f);
  Glow(d, sun, 12 * u, 12 * u, 0xFFFFF4, c.alpha * 0.95f);
  d->AddRectFilledMultiColor(ImVec2(sun.x - 70 * u, sun.y - 0.6f * u), ImVec2(sun.x, sun.y + 0.6f * u), Color(0xFFFFFF, 0),
                             Color(0xFFFFFF, c.alpha * 0.7f), Color(0xFFFFFF, c.alpha * 0.7f), Color(0xFFFFFF, 0));
  d->AddRectFilledMultiColor(ImVec2(sun.x, sun.y - 0.6f * u), ImVec2(sun.x + 70 * u, sun.y + 0.6f * u),
                             Color(0xFFFFFF, c.alpha * 0.7f), Color(0xFFFFFF, 0), Color(0xFFFFFF, 0), Color(0xFFFFFF, c.alpha * 0.7f));
  // The lens flare: soft hexagons down the line from the sun through the globe.
  for (int i = 1; i <= 4; ++i) {
    const float f = 0.55f + 0.42f * float(i);
    const ImVec2 p(sun.x + (g.x - gr * 0.9f - sun.x) * f, sun.y + (horizon - sun.y) * f * 0.62f);
    const float r = (3 + 3.5f * Hash(i, 44)) * u;
    d->AddNgonFilled(p, r, Color(i % 2 ? 0xBFF4FF : 0xFFFFFF, c.alpha * 0.16f), 6);
    d->AddNgon(p, r, Color(0xFFFFFF, c.alpha * 0.30f), 6, 0.8f * s);
  }
  // The shore: glossy green hills along the horizon, a gloss on their crests, and the water's glints.
  Ellipse(d, ImVec2(g.x - gr * 2.1f, horizon + 4 * u), gr * 2.0f, 11 * u, Color(0x2E9A3A, c.alpha), 40);
  Ellipse(d, ImVec2(g.x + gr * 1.6f, horizon + 4 * u), gr * 1.9f, 9 * u, Color(0x48B83E, c.alpha), 40);
  Ellipse(d, ImVec2(g.x - gr * 0.4f, horizon + 3 * u), gr * 1.3f, 7 * u, Color(0x6FD84C, c.alpha), 32);
  Ellipse(d, ImVec2(g.x - gr * 0.6f, horizon - 2.5f * u), gr * 0.7f, 1.2f * u, Color(0xE8FFD8, c.alpha * 0.7f), 16);
  for (int i = 0; i < 6; ++i) {
    const float gx = st.x0 + (st.x1 - st.x0) * std::fmod(Hash(i, 45) + t * 0.02f * (1 + Hash(i, 46)), 1.0f);
    const float gy = horizon + 5 * u + (c.max.y - horizon - 6 * u) * Hash(i, 47);
    const float gl = (6 + 10 * Hash(i, 48)) * u;
    d->AddRectFilledMultiColor(ImVec2(gx - gl, gy), ImVec2(gx + gl, gy + 0.8f * u), Color(0xFFFFFF, 0),
                               Color(0xFFFFFF, c.alpha * 0.55f), Color(0xFFFFFF, c.alpha * 0.55f), Color(0xFFFFFF, 0));
  }
  const Scene sc(c);
  for (int i = 0; i < 4; ++i) sc.Cloud(sc.Across(std::fmod(Hash(i, 49) + t * 0.012f, 1.0f)), -22 + 20 * Hash(i, 50), 0.8f + 0.7f * Hash(i, 51), 0xFFFFFF, 0.85f);
  // A dolphin leaping through the orbits' plane: up out of the water, over, back in, with its splashes.
  for (int k = 0; k < 2; ++k) {
    const float f = std::fmod(t * 0.36f + 0.32f + 0.5f * float(k), 1.0f), side = k ? 1.0f : -1.0f, an = 3.1416f * (1 - f);
    const float dx = side * 62 + 26 * std::cos(an) * -side, dy = 27 - 37 * std::sin(an), turn = std::atan2(37 * std::cos(an), 26 * std::sin(an) + 6);
    const auto fin = [&](std::initializer_list<ImVec2> pts, uint32_t rgb) { sc.ShapeAt(pts, dx, dy, 1.05f, -side * turn, -side, rgb); };
    fin({{-13, 1}, {-20, -4}, {-19, 1}, {-22, 5}, {-13, 3.4f}}, 0x2A6AA8), fin({{-3, -4}, {-6, -10}, {4, -4.6f}}, 0x2A6AA8);
    fin({{-15, 1.6f}, {-6, -4}, {3, -5}, {11, -2.6f}, {13, -0.6f}, {18.4f, 0.8f}, {13, 2.6f}, {4, 4.4f}, {-6, 4}}, 0x3E8ACA), fin({{-7, 3.4f}, {4, 1.6f}, {13, 1.4f}, {13, 2.4f}, {4, 4.4f}, {-6, 4}}, 0xEAF6FF), fin({{2, 3}, {-3, 9}, {6, 3.4f}}, 0x2A6AA8);
    for (int i = 0; i < 6; ++i) {
      const float g = std::fmod(f + 0.06f * Hash(i, 60), 1.0f), out = g < 0.3f ? g / 0.3f : g > 0.82f ? (g - 0.82f) / 0.18f : 0.0f;
      if (out > 0) sc.Dot(side * 62 + (g < 0.5f ? side : -side) * 26 + (Hash(i, 61) - 0.5f) * 20 * out, 28 - 15 * out * (1.5f - out), 1.5f * (1 - out * 0.6f), 0xFFFFFF, 1 - out * 0.7f, 8);
    }
  }
  for (int i = 0; i < 44; ++i) {  // grass along the shore
    const float gx = -56 + 100 * float(i) / 43, gy = 26 + 3.4f * Hash(i, 62), tall = 5 + 5 * Hash(i, 63), bend = 1.8f * std::sin(t * 1.6f + gx * 0.12f) + 2 * (Hash(i, 64) - 0.5f);
    sc.Tri({gx - 0.9f, gy}, {gx + 0.9f, gy}, {gx + bend, gy - tall}, i % 3 ? 0x5AD04A : 0xB8F06A);
  }
  // The globe: a halo, a blue glass body lit from below, a turning grid, a rim and a gloss.
  Glow(d, g, gr * 1.7f, gr * 1.7f, 0xC8F6FF, c.alpha * 0.45f);
  Ellipse(d, g, gr, gr, Color(0x1666C8, c.alpha * 0.92f), 40);
  Glow(d, ImVec2(g.x + gr * 0.15f, g.y + gr * 0.35f), gr * 0.95f, gr * 0.8f, 0x6FE8FF, c.alpha * 0.75f);
  const ImU32 grid = Color(0xDFFBFF, c.alpha * 0.40f);
  for (int k = 0; k < 4; ++k) {
    const float lon = std::fmod(t * 0.35f + float(k) * 0.785f, 3.14159f);
    Arc(d, g, gr * std::cos(lon), gr, -1.5708f, 1.5708f, grid, 0.9f * s, 14);
  }
  Arc(d, g, gr, gr * 0.16f, 0, 6.2832f, grid, 0.9f * s, 24);
  for (int k = -1; k <= 1; k += 2) Arc(d, ImVec2(g.x, g.y + float(k) * gr * 0.5f), gr * 0.86f, gr * 0.12f, 0, 6.2832f, grid, 0.9f * s, 20);
  d->AddCircle(g, gr, Color(0xE8FFFF, c.alpha * 0.85f), 40, 1.3f * s);
  Ellipse(d, ImVec2(g.x - gr * 0.28f, g.y - gr * 0.55f), gr * 0.52f, gr * 0.26f, Color(0xFFFFFF, c.alpha * 0.55f), 24);
  // Two orbits round it, tilted, each with a light running round.
  for (int k = 0; k < 2; ++k) {
    const float rx = gr * (1.75f + 0.45f * float(k)), ry = gr * (0.38f + 0.12f * float(k));
    const ImVec2 o(g.x, g.y + float(k) * 2 * u);
    Arc(d, o, rx, ry, 0, 6.2832f, Color(0xFFFFFF, c.alpha * 0.45f), 1.0f * s, 40);
    const float p = t * (0.9f - 0.3f * float(k)) + float(k) * 2.0f;
    const ImVec2 dot(o.x + std::cos(p) * rx, o.y + std::sin(p) * ry);
    Glow(d, dot, 6 * u, 6 * u, 0xFFFFFF, c.alpha * 0.9f);
  }
  // Bubbles rising: a tinted body, a rim, a highlight.
  for (int i = 0; i < 8; ++i) {
    const float r = (2.5f + 5 * Hash(i, 40)) * u, speed = (8 + 10 * Hash(i, 41)) * u;
    const float bx = st.x0 + (st.x1 - st.x0) * Hash(i, 42) + std::sin(t * 1.3f + float(i)) * 3 * u;
    const float by = c.max.y + r - std::fmod(h * Hash(i, 43) + t * speed, h + 2 * r);
    d->AddCircleFilled(ImVec2(bx, by), r, Color(0xC8F4FF, c.alpha * 0.14f), 14);
    d->AddCircle(ImVec2(bx, by), r, Color(0xFFFFFF, c.alpha * 0.6f), 14, 0.9f * s);
    Ellipse(d, ImVec2(bx - r * 0.38f, by - r * 0.42f), r * 0.32f, r * 0.2f, Color(0xFFFFFF, c.alpha * 0.85f), 10);
  }
  Scrim(c, 0x06306A, 0.50f);
  // Aero glass: the top half lit.
  d->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, c.min.y + h * 0.46f), Color(0xFFFFFF, c.alpha * 0.18f),
                             Color(0xFFFFFF, c.alpha * 0.22f), Color(0xFFFFFF, c.alpha * 0.03f), Color(0xFFFFFF, c.alpha * 0.03f));
  d->PopClipRect();
  Edge(c, 0xCFF6FF, 0.6f);
  (void)w;
}

// Frutiger Metro, after the late-2000s vector wallpapers and music ads the name now means (not
// the phone tiles): hot magenta with sunburst rays turning, black-and-white target circles
// pulsing, a halftone of dots, white curls, stars, a black city skyline with paint splatter
// dripping off it, music notes floating up.
void FrutigerMetro(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), u = st.u, a = c.alpha * 0.97f;
  const bool focus = c.HasFocus();
  const ImU32 hot = Color(0xFF2E9A, a), deep = Color(0x9A0F78, a);
  if (focus) d->AddRectFilledMultiColor(c.min, c.max, hot, deep, deep, hot);
  else d->AddRectFilledMultiColor(c.min, c.max, deep, hot, hot, deep);
  d->PushClipRect(c.min, c.max, true);
  const ImU32 ink = Color(0x0A0A0E, c.alpha), white = Color(0xFFFFFF, c.alpha);
  const float px = focus ? st.cx : st.fx, ground = c.max.y;
  // Sunburst: lighter wedges round the middle, turning slowly.
  const ImVec2 sun(px, c.min.y + h * 0.45f);
  for (int i = 0; i < 12; ++i) {
    const float a0 = t * 0.15f + 6.2832f * float(i) / 12, a1 = a0 + 6.2832f / 24;
    d->AddTriangleFilled(sun, ImVec2(sun.x + std::cos(a0) * w, sun.y + std::sin(a0) * w),
                         ImVec2(sun.x + std::cos(a1) * w, sun.y + std::sin(a1) * w), Color(0xFF8AD0, c.alpha * 0.22f));
  }
  // A halftone: dots shrinking away from the top-left of the scenery.
  for (int r = 0; r < 5; ++r)
    for (int k = 0; k < 7; ++k) {
      const float f = (float(r) + float(k)) / 10.0f, dot = (2.2f - 2.0f * f) * u;
      if (dot < 0.4f) continue;
      d->AddCircleFilled(ImVec2(st.x0 + float(k) * 6 * u, c.min.y + (3 + float(r) * 6) * u), dot, Color(0x0A0A0E, c.alpha * 0.45f), 8);
    }
  // A rainbow ribbon swinging through behind the targets.
  const Scene sc(c);
  {
    constexpr uint32_t kBands[] = {0xFFE24A, 0xFF8A2E, 0xFFFFFF, 0x18D8F0, 0x7A3AF0};
    const auto mid_y = [&](float x) { return 3 - 21 * std::sin(x * 0.021f + t * 0.55f) - 5 * std::sin(x * 0.05f - t * 0.4f); };
    for (int b = 0; b < 5; ++b)
      for (float x = sc.Left(); x < sc.Right(); x += 11) {
        const float o0 = -9 + 4 * float(b) * (1 + 0.25f * std::sin(x * 0.02f + t)), o1 = -9 + 4 * float(b) * (1 + 0.25f * std::sin((x + 11) * 0.02f + t));
        d->AddQuadFilled(sc.P(x, mid_y(x) + o0), sc.P(x + 11.1f, mid_y(x + 11) + o1), sc.P(x + 11.1f, mid_y(x + 11) + o1 + 4), sc.P(x, mid_y(x) + o0 + 4), sc.C(kBands[b], 0.95f));
      }
  }
  // Targets: a big white-and-pink one in the middle, a black-and-cyan one, a small one, pulsing.
  const float pulse = 1 + 0.05f * std::sin(t * 3.0f);
  const float big = focus ? (c.focus_max.y - c.focus_min.y) * 0.38f : 22 * u;
  Target(d, ImVec2(px, c.min.y + h * 0.44f), big * 1.25f * pulse, 5, white, Color(0xFF8AD0, c.alpha));
  Target(d, ImVec2(px - big * 1.75f, c.min.y + h * 0.30f), big * 0.6f * (2 - pulse), 4, ink, Color(0x18D8F0, c.alpha));
  Target(d, ImVec2(px + big * 1.45f, c.min.y + h * 0.72f), big * 0.32f, 3, ink, white);
  // White curls turning, stars twinkling.
  Curl(d, ImVec2(px + big * 1.5f, c.min.y + h * 0.3f), big * 0.6f, 1.6f, t * 0.8f, Color(0xFFFFFF, c.alpha * 0.85f), 1.4f * u);
  Curl(d, ImVec2(px - big * 2.1f, c.min.y + h * 0.75f), big * 0.5f, 1.4f, -t * 0.6f, Color(0xFFFFFF, c.alpha * 0.7f), 1.1f * u);
  Star5(d, ImVec2(px + big * 1.0f, c.min.y + h * 0.12f), (5 + 1.5f * std::sin(t * 2.4f)) * u, t * 0.3f, ink);
  Star5(d, ImVec2(px - big * 0.6f, c.min.y + h * 0.80f), (3.5f + std::sin(t * 2.0f + 1)) * u, -t * 0.4f, white);
  Star5(d, ImVec2(px - big * 2.0f, c.min.y + h * 0.2f), (3 + std::sin(t * 2.7f + 2)) * u, 0.3f, Color(0xD8FF3A, c.alpha));
  // Music notes floating up and fading.
  for (int i = 0; i < 2; ++i) {
    const float f = std::fmod(t * 0.25f + 0.5f * float(i), 1.0f);
    const ImVec2 n(px + (i ? -1.0f : 1.0f) * big * (0.9f + 0.3f * f), ground - h * (0.25f + 0.7f * f));
    const ImU32 col = Color(0x0A0A0E, c.alpha * std::sin(f * 3.14159f));
    Ellipse(d, n, 2.6f * u, 1.9f * u, col, 12);
    d->AddRectFilled(ImVec2(n.x + 1.8f * u, n.y - 9 * u), ImVec2(n.x + 2.8f * u, n.y), col);
    d->AddQuadFilled(ImVec2(n.x + 2.8f * u, n.y - 9 * u), ImVec2(n.x + 6 * u, n.y - 6 * u), ImVec2(n.x + 6 * u, n.y - 4.5f * u),
                     ImVec2(n.x + 2.8f * u, n.y - 7 * u), col);
  }
  for (int i = 0; i < 3; ++i) {  // butterflies
    const float bx = (i == 0 ? 62.0f : i == 1 ? -78.0f : 92.0f) + 7 * std::sin(t * 0.8f + float(i) * 2), by = (i == 1 ? 4.0f : -18.0f + 22 * float(i / 2)) + 4 * std::sin(t * 1.7f + float(i)), flap = 0.35f + 0.65f * std::fabs(std::sin(t * 6 + float(i)));
    for (const float side : {-1.0f, 1.0f}) sc.Tilted(bx + side * 4.6f * flap, by - 3, 5.4f * flap, 4.4f, side * -0.6f, 0x0A0A0E, 1, 14), sc.Tilted(bx + side * 3.4f * flap, by + 3, 3.8f * flap, 3.2f, side * 0.6f, 0x0A0A0E, 1, 12), sc.Tilted(bx + side * 4.8f * flap, by - 3, 3 * flap, 2.4f, side * -0.6f, i == 1 ? 0xFFE24A : 0x18D8F0, 1, 10);
    sc.Oval(bx, by, 0.9f, 5, 0x0A0A0E, 1, 10);
  }
  // The skyline: black towers along the bottom, a splatter on it dripping down.
  for (int i = 0; i < (c.bare ? 36 : 16); ++i) {
    const float bx = st.x0 - 20 * u + float(i) * 9 * u, bw = (6 + 5 * Hash(i, 52)) * u, bh = (6 + 16 * Hash(i, 53)) * u;
    d->AddRectFilled(ImVec2(bx, ground - bh), ImVec2(bx + bw, ground), ink);
    if (Hash(i, 54) > 0.6f) d->AddRectFilled(ImVec2(bx + bw * 0.45f, ground - bh - 4 * u), ImVec2(bx + bw * 0.55f, ground - bh), ink);
  }
  for (int i = 0; i < 6; ++i) {
    const ImVec2 sp(px - big * 1.6f + float(i) * 5 * u + 3 * Hash(i, 55) * u, ground - (14 + 10 * Hash(i, 56)) * u);
    d->AddCircleFilled(sp, (1.5f + 3 * Hash(i, 57)) * u, ink, 12);
  }
  // Drips running off the splatter and the skyline.
  for (int i = 0; i < 5; ++i) {
    const float dx = px - big * 1.7f + float(i) * 6 * u + 2 * Hash(i, 58) * u;
    const float len = (4 + 6 * Hash(i, 59)) * u * (0.8f + 0.2f * std::sin(t * 0.8f + float(i)));
    const float top = ground - (12 + 6 * Hash(i, 56)) * u;
    d->AddRectFilled(ImVec2(dx - 0.7f * u, top), ImVec2(dx + 0.7f * u, top + len), ink);
    d->AddCircleFilled(ImVec2(dx, top + len), 1.1f * u, ink, 8);
  }
  Scrim(c, 0x0A0A0E, 0.55f);
  d->PopClipRect();
  Edge(c, 0xFF8AD0, 0.55f);
}

// The colour of polished chrome at height f (-1 top .. 1 bottom of a blob): a light sky above, a
// dark band, a sharp bright horizon just under the middle, then the floor's reflection.
uint32_t Chrome(float f) {
  struct Stop { float at; uint32_t rgb; };
  constexpr Stop kStops[] = {{-1.0f, 0xF2F6FF}, {-0.45f, 0xA8B4CC}, {-0.08f, 0x2A3044}, {0.02f, 0xFFFFFF},
                             {0.22f, 0x9AA8C4}, {0.65f, 0x5A6380}, {1.0f, 0xC9D4EA}};
  for (int i = 1; i < int(std::size(kStops)); ++i)
    if (f <= kStops[i].at)
      return Mix(kStops[i - 1].rgb, kStops[i].rgb, (f - kStops[i - 1].at) / (kStops[i].at - kStops[i - 1].at));
  return kStops[std::size(kStops) - 1].rgb;
}

// A wobbling liquid-chrome blob of radius r, drawn in horizontal slices, tinted `tint` at its rim.
void ChromeBlob(const Canvas& c, ImVec2 at, float r, float t, float seed, uint32_t tint) {
  auto* d = c.draw;
  constexpr int kSlices = 30;
  for (int i = 0; i < kSlices; ++i) {
    const float f0 = -1 + 2 * float(i) / kSlices, f1 = -1 + 2 * float(i + 1) / kSlices;
    const auto half = [&](float f) { return r * std::sqrt(std::max(0.0f, 1 - f * f)) * (1 + 0.10f * std::sin(f * 4.0f + t * 2.2f + seed) + 0.05f * std::sin(f * 9.0f - t * 3.1f + seed)); };
    const auto mid = [&](float f) { return at.x + 0.12f * r * std::sin(f * 3.0f + t * 1.5f + seed); };
    const float y0 = at.y + f0 * r, y1 = at.y + f1 * r;
    const uint32_t top = Chrome(f0), bottom = Chrome(f1);
    const uint32_t edge_top = Mix(top, tint, 0.45f), edge_bottom = Mix(bottom, tint, 0.45f);
    for (const float side : {-1.0f, 1.0f})
      GradientQuad(d, ImVec2(mid(f0), y0), ImVec2(mid(f0) + side * half(f0), y0), ImVec2(mid(f1) + side * half(f1), y1), ImVec2(mid(f1), y1),
                   Color(top, c.alpha), Color(edge_top, c.alpha), Color(edge_bottom, c.alpha), Color(bottom, c.alpha));
  }
  Ellipse(d, ImVec2(at.x - r * 0.35f, at.y - r * 0.55f), r * 0.28f, r * 0.12f, Color(0xFFFFFF, c.alpha * 0.9f), 16);
}

// A chrome four-point star: a light outer star, a dark bevel inside, a white core.
void ChromeStar(ImDrawList* d, ImVec2 p, float r, float alpha) {
  Sparkle(d, p, r, Color(0xE6ECFA, alpha));
  Sparkle(d, ImVec2(p.x + r * 0.05f, p.y + r * 0.05f), r * 0.72f, Color(0x4A5574, alpha));
  Sparkle(d, ImVec2(p.x - r * 0.04f, p.y - r * 0.04f), r * 0.5f, Color(0xFFFFFF, alpha));
}

// Y2K Chrome, after the turn-of-the-millennium futurism: an electric-blue field with a wire grid
// floor running to the horizon, a wireframe globe turning, a liquid-chrome blob in a chrome ring
// before it, a big chrome star and small stars twinkling.
void Y2kChrome(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), u = st.u, a = c.alpha * 0.97f;
  const bool focus = c.HasFocus();
  const ImU32 deep = Color(0x06104A, a), bright = Color(0x2357D6, a), floor = Color(0x0A1C6E, a);
  const float horizon = c.min.y + h * 0.66f;
  if (focus) d->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, horizon), bright, deep, deep, bright);
  else d->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, horizon), deep, bright, bright, deep);
  VGradient(d, ImVec2(c.min.x, horizon), c.max, floor, Color(0x030828, a));
  d->PushClipRect(c.min, c.max, true);
  // The grid floor: lines running to a vanishing point, rows sliding toward you.
  const ImU32 wire = Color(0x7FD8FF, c.alpha * 0.35f);
  for (int i = -9; i <= 9; ++i)
    d->AddLine(ImVec2(st.fx + float(i) * 6 * u, horizon), ImVec2(st.fx + float(i) * 40 * u, c.max.y), wire, 0.9f * s);
  for (int i = 0; i < 4; ++i) {
    const float f = (float(i) + std::fmod(t * 0.4f, 1.0f)) / 4;
    const float y = horizon + (c.max.y - horizon) * f * f;
    d->AddLine(ImVec2(c.min.x, y), ImVec2(c.max.x, y), wire, 0.9f * s);
  }
  d->AddRectFilledMultiColor(ImVec2(c.min.x, horizon - 3 * u), ImVec2(c.max.x, horizon + 1.5f * u), Color(0x9FE8FF, 0),
                             Color(0x9FE8FF, 0), Color(0x9FE8FF, c.alpha * 0.55f), Color(0x9FE8FF, c.alpha * 0.55f));
  // The wireframe globe, turning: meridians brighter on the near side, three parallels.
  const float gr = focus ? (c.focus_max.y - c.focus_min.y) * 0.40f : 28 * u;
  const ImVec2 g(st.fx + (focus ? 0 : 6 * u), st.cy - 3 * u);
  Glow(d, g, gr * 1.5f, gr * 1.5f, 0x3FE8FF, c.alpha * 0.22f);
  for (int k = 0; k < 6; ++k) {
    const float lon = std::fmod(t * 0.5f + float(k) * 0.5236f, 3.14159f);
    const float near_side = std::sin(lon);
    Arc(d, g, gr * std::cos(lon), gr, -1.5708f, 1.5708f, Color(0xA8F0FF, c.alpha * (0.25f + 0.4f * near_side)), 0.9f * s, 14);
  }
  for (int k = -1; k <= 1; ++k) {
    const float lat = float(k) * 0.55f;
    Arc(d, ImVec2(g.x, g.y + std::sin(lat) * gr), gr * std::cos(lat), gr * 0.16f, 0, 6.2832f, Color(0xA8F0FF, c.alpha * 0.45f),
        0.9f * s, 24);
  }
  d->AddCircle(g, gr, Color(0xC8F6FF, c.alpha * 0.7f), 32, 1.1f * s);
  // The chrome ring and the blob inside it (the ring's near half over the blob).
  const ImVec2 ring(g.x - gr * 0.25f, g.y + gr * 0.25f);
  const float rx = gr * 1.05f, ry = (gr * 0.28f) * (1 + 0.25f * std::sin(t * 0.7f));
  const auto band = [&](float a0, float a1) {
    for (int i = 0; i < 12; ++i) {
      const float p0 = a0 + (a1 - a0) * float(i) / 12, p1 = a0 + (a1 - a0) * float(i + 1) / 12;
      const float shade = 0.5f + 0.5f * std::sin((p0 + p1) / 2 + t);
      d->AddLine(ImVec2(ring.x + std::cos(p0) * rx, ring.y + std::sin(p0) * ry),
                 ImVec2(ring.x + std::cos(p1) * rx, ring.y + std::sin(p1) * ry), Color(Mix(0x5A6684, 0xF4F8FF, shade), c.alpha),
                 2.6f * u);
    }
  };
  band(3.14159f, 6.28318f);
  ChromeBlob(c, ring, gr * 0.62f, t, 0.0f, 0x7AD8FF);
  ChromeBlob(c, ImVec2(g.x + gr * 0.95f, g.y + gr * 0.55f), gr * 0.24f, t * 1.3f, 2.0f, 0xC9A6FF);
  band(0.0f, 3.14159f);
  // A heads-up display round it: brackets, a turning dial, a readout, a level.
  const Scene sc(c);
  {
    const uint32_t hud = 0x8AF4FF;
    for (const float side : {-1.0f, 1.0f})
      for (const float up : {-1.0f, 1.0f}) sc.Line(6 + side * 50, -3 + up * 29, 6 + side * 41, -3 + up * 29, hud, 0.9f, 1.1f), sc.Line(6 + side * 50, -3 + up * 29, 6 + side * 50, -3 + up * 20, hud, 0.9f, 1.1f);
    for (int k = 0; k < 3; ++k) sc.Ring(-76, -8, 15 - 4 * float(k), 15 - 4 * float(k), t * (k % 2 ? -1.1f : 0.8f) + float(k), t * (k % 2 ? -1.1f : 0.8f) + float(k) + 4.2f, hud, 0.8f, 1.5f, 20);
    sc.Text("2000", -76, -8, 7, 0xFFFFFF);
    for (int k = 0; k < 9; ++k) sc.Box(68 + 5 * float(k), 12 - 22 * (0.25f + 0.75f * std::fabs(std::sin(t * 1.8f + float(k) * 0.7f))), 71.4f + 5 * float(k), 12, k < 6 ? hud : 0xC9A6FF, 0.8f);
    sc.Line(66, 14, 114, 14, hud, 0.9f, 0.9f), sc.Text("SYSTEM: ICE COLD", 90, -23, 6, 0xFFFFFF, 0.9f);
  }
  // The big chrome star, breathing, and small stars twinkling.
  ChromeStar(d, ImVec2(g.x + gr * 0.9f, g.y - gr * 0.75f), gr * (0.42f + 0.05f * std::sin(t * 1.6f)), c.alpha);
  for (int i = 0; i < 7; ++i) {
    const float phase = std::fmod(t * 0.8f + Hash(i, 60), 1.0f);
    const float r = std::sin(phase * 3.14159f) * (2.5f + 4 * Hash(i, 61)) * u;
    const ImVec2 p(st.x0 + (st.x1 - st.x0) * Hash(i, 62), c.min.y + h * (0.1f + 0.5f * Hash(i, 63)));
    Sparkle(d, p, r, Color(0xFFFFFF, c.alpha * 0.95f));
  }
  for (int i = 0; i < 12; ++i)
    Sparkle(d, ImVec2(c.min.x + w * Hash(i, 64), c.min.y + h * 0.6f * Hash(i, 65)), (1.2f + 1.5f * Hash(i, 66)) * s,
            Color(0xBFD8FF, c.alpha * (0.25f + 0.25f * std::sin(t * 2 + float(i)))));
  Scrim(c, 0x050C3A, 0.45f);
  d->PopClipRect();
  d->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, c.min.y + 1.5f * s), Color(0xF4F8FF, c.alpha), Color(0xC0C8DA, c.alpha),
                             Color(0xC0C8DA, c.alpha), Color(0xF4F8FF, c.alpha));
  Edge(c, 0xA8B4CC, 0.6f);
}

// Vaporwave: a purple dusk going pink at the horizon, a striped sun setting into a scrolling
// cyan-and-purple checkerboard, a magenta palm before it, a wireframe triangle, and an old desktop
// window "AESTHETIC.EXE" floating over it all, scanlines over everything.
void Vaporwave(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), u = st.u, a = c.alpha * 0.97f;
  const bool focus = c.HasFocus();
  const float fw = focus ? c.focus_max.x - c.focus_min.x : 0;
  const float horizon = c.min.y + h * 0.60f, depth = c.max.y - horizon;
  VGradient(d, c.min, ImVec2(c.max.x, c.min.y + h * 0.25f), Color(0x1C0A3C, a), Color(0x4A1A7A, a));
  VGradient(d, ImVec2(c.min.x, c.min.y + h * 0.25f), ImVec2(c.max.x, horizon), Color(0x4A1A7A, a), Color(0xE45BC0, a));
  d->PushClipRect(c.min, c.max, true);
  const Scene sc(c);
  sc.Stars(34, -12);
  for (int i = 0; i < 12; ++i) {  // wireframe mountains along the horizon
    const float x = -165 + 30 * float(i), tall = 10 + 12 * Hash(i, 72), base = -37 + 74 * 0.60f;
    if (std::fabs(x) < 34 && !focus) continue;
    sc.Tri({x - 24, base}, {x, base - tall}, {x + 24, base}, 0x2A0E56);
    for (const float k : {-24.0f, -8.0f, 8.0f, 24.0f}) sc.Line(x, base - tall, x + k, base, 0xFF71CE, 0.75f, 0.7f);
  }
  // The wireframe triangle, point down, behind the sun.
  const ImVec2 sun(focus ? st.cx + fw * 0.12f : st.fx + 2 * u, horizon);
  const float R = focus ? fw * 0.38f : 26 * u;
  {
    const float tr = R * 1.25f, bob = std::sin(t * 0.6f) * 1.5f * u;
    d->AddTriangle(ImVec2(sun.x - tr, c.min.y + 3 * u + bob), ImVec2(sun.x + tr, c.min.y + 3 * u + bob),
                   ImVec2(sun.x, horizon - 2 * u + bob), Color(0x01CDFE, c.alpha * 0.55f), 1.2f * s);
  }
  // The sun: a glow, then slices from yellow at the top to pink, the lower ones cut by gaps
  // that widen toward the horizon and drift down.
  Glow(d, ImVec2(sun.x, sun.y - R * 0.4f), R * 1.9f, R * 1.3f, 0xFF71CE, c.alpha * 0.45f);
  constexpr int kSlices = 20;
  const float drift = std::fmod(t * 0.25f, 1.0f);
  for (int i = 0; i < kSlices; ++i) {
    // Thinner toward the top, where the edge turns fastest.
    const float f0 = std::pow(float(i) / kSlices, 1.7f), f1 = std::pow(float(i + 1) / kSlices, 1.7f);
    float y0 = sun.y - R * (1 - f0), y1 = sun.y - R * (1 - f1);
    const float fm = (f0 + f1) / 2;
    if (fm > 0.45f) {
      const float cut = std::clamp((fm - 0.45f) * 1.6f * (0.7f + 0.6f * drift), 0.0f, 0.8f);
      y1 = y0 + (y1 - y0) * (1 - cut);
    }
    const float hw0 = std::sqrt(std::max(0.0f, R * R - (sun.y - y0) * (sun.y - y0)));
    const float hw1 = std::sqrt(std::max(0.0f, R * R - (sun.y - y1) * (sun.y - y1)));
    const ImU32 col = Color(Mix(0xFFF27A, 0xFF4FA8, fm), c.alpha);
    d->AddQuadFilled(ImVec2(sun.x - hw0, y0), ImVec2(sun.x + hw0, y0), ImVec2(sun.x + hw1, y1), ImVec2(sun.x - hw1, y1), col);
  }
  // The floor: a checkerboard in perspective, scrolling toward the viewer.
  const float scroll = std::fmod(t * 0.5f, 1.0f);
  constexpr int kRows = 7;
  const auto row_y = [&](float r) {
    const float f = std::clamp(r / kRows, 0.0f, 1.0f);
    return horizon + depth * f * f;
  };
  for (int r = -1; r < kRows; ++r) {
    const float y0 = row_y(std::max(float(r) + scroll, 0.0f)), y1 = row_y(float(r + 1) + scroll);
    if (y1 <= y0) continue;
    const float k0 = 0.15f + 0.85f * (y0 - horizon) / depth, k1 = 0.15f + 0.85f * (y1 - horizon) / depth;
    const float cell = 30 * u;
    for (int col = -16; col < 16; ++col) {
      const bool dark = ((col + r) & 1) != 0;
      const ImU32 fill = dark ? Color(0x1E0838, c.alpha * 0.97f) : Color(0x01CDFE, c.alpha * 0.70f);
      d->AddQuadFilled(ImVec2(sun.x + float(col) * cell * k0, y0), ImVec2(sun.x + float(col + 1) * cell * k0, y0),
                       ImVec2(sun.x + float(col + 1) * cell * k1, y1), ImVec2(sun.x + float(col) * cell * k1, y1), fill);
    }
  }
  d->AddRectFilledMultiColor(ImVec2(c.min.x, horizon), ImVec2(c.max.x, horizon + 5 * u), Color(0xFF71CE, c.alpha * 0.7f),
                             Color(0xFF71CE, c.alpha * 0.7f), Color(0xFF71CE, 0), Color(0xFF71CE, 0));
  // A palm, swaying, magenta into violet against the sun: a curved trunk, nine fronds.
  {
    const ImVec2 base(focus ? c.focus_max.x - fw * 0.02f : sun.x + R * 1.05f, c.max.y + 2 * u);
    const float sway = std::sin(t * 0.9f) * 2 * u;
    const ImVec2 top(base.x - 9 * u + sway, c.min.y + h * 0.16f);
    d->AddBezierQuadratic(base, ImVec2(base.x + 6 * u, (base.y + top.y) / 2), top, Color(0x5A1470, c.alpha), 3.2f * u, 14);
    for (int i = 0; i < 9; ++i) {
      const float an = 3.14159f * (0.95f + 1.1f * float(i) / 8) + std::sin(t * 1.3f + float(i)) * 0.06f;
      const float len = (15 + 7 * Hash(i, 70)) * u;
      const ImVec2 tip(top.x + std::cos(an) * len * 1.2f, top.y + std::sin(an) * len * 0.5f + len * 0.6f);
      const ImVec2 mid(top.x + std::cos(an) * len * 0.7f, top.y + std::sin(an) * len * 0.6f - 2.5f * u);
      d->AddBezierQuadratic(top, mid, tip, Color(Mix(0xD13CC0, 0x6A1A8A, Hash(i, 71)), c.alpha), 2.6f * u, 10);
    }
  }
  // A broken column, standing on nothing in particular.
  {
    const float x = focus ? 26.0f : 78.0f, by = 1.2f * std::sin(t * 0.8f + 1);
    sc.Oval(x, 35, 15, 2.4f, 0x10061C, 0.5f, 18);
    sc.Box(x - 13, 29 + by, x + 13, 33 + by, 0xF6DCF4), sc.Box(x - 10.6f, 26 + by, x + 10.6f, 29 + by, 0xD8A8E0);
    sc.d->AddRectFilledMultiColor(sc.P(x - 8.4f, -8 + by), sc.P(x + 8.4f, 26 + by), sc.C(0xFFF4FF), sc.C(0xB07AD0), sc.C(0xA060C8), sc.C(0xF0C0EC));
    for (int k = -2; k <= 2; ++k) sc.Box(x + 3.2f * float(k) - 0.5f, -7 + by, x + 3.2f * float(k) + 0.5f, 25 + by, 0x8A4AB0, 0.55f);
    sc.Box(x - 12, -12 + by, x + 12, -8 + by, 0xF6DCF4), sc.Dot(x - 11, -8 + by, 4, 0xF6DCF4, 1, 16), sc.Dot(x + 11, -8 + by, 4, 0xD8A8E0, 1, 16), sc.Dot(x - 11, -8 + by, 1.8f, 0xA060C8, 1, 10), sc.Dot(x + 11, -8 + by, 1.8f, 0xA060C8, 1, 10);
  }
  // The window: grey bevelled frame, a navy-to-pink title bar, a progress bar filling.
  {
    const float ww = focus ? fw * 0.62f : 60 * u, wh = ww * 0.48f;
    const float bob = std::sin(t * 1.1f) * 1.5f * u;
    const ImVec2 w0(focus ? c.focus_min.x + fw * 0.03f : sun.x - R - ww * 0.55f, c.min.y + h * 0.10f + bob), w1(w0.x + ww, w0.y + wh);
    d->AddRectFilled(ImVec2(w0.x + 3 * u, w0.y + 3 * u), ImVec2(w1.x + 3 * u, w1.y + 3 * u), Color(0x10061C, c.alpha * 0.5f));
    d->AddRectFilled(w0, w1, Color(0xC3C3C3, c.alpha));
    d->AddLine(w0, ImVec2(w1.x, w0.y), Color(0xFFFFFF, c.alpha), 1.0f * u);
    d->AddLine(w0, ImVec2(w0.x, w1.y), Color(0xFFFFFF, c.alpha), 1.0f * u);
    d->AddLine(ImVec2(w0.x, w1.y), w1, Color(0x404040, c.alpha), 1.0f * u);
    d->AddLine(ImVec2(w1.x, w0.y), w1, Color(0x404040, c.alpha), 1.0f * u);
    const float bar = std::max(wh * 0.30f, 7 * u);
    const ImVec2 t0(w0.x + 1.5f * u, w0.y + 1.5f * u), t1(w1.x - 1.5f * u, w0.y + 1.5f * u + bar);
    d->AddRectFilledMultiColor(t0, t1, Color(0x000080, c.alpha), Color(0xE85BC8, c.alpha), Color(0xE85BC8, c.alpha),
                               Color(0x000080, c.alpha));
    const float box = bar - 2.5f * u;
    if (c.font) {
      const char* title = "AESTHETIC.EXE";
      const float room = t1.x - t0.x - box - 4 * u;
      const float size = std::min(bar * 0.92f, room / std::max(c.font->CalcTextSizeA(1.0f, FLT_MAX, 0, title).x, 1.0f));
      d->AddText(c.font, size, ImVec2(t0.x + 1.5f * u, t0.y + (bar - size) / 2), Color(0xFFFFFF, c.alpha), title);
    }
    const ImVec2 x0(t1.x - box - 1.2f * u, t0.y + 1.2f * u), x1(t1.x - 1.2f * u, t1.y - 1.2f * u);
    d->AddRectFilled(x0, x1, Color(0xC3C3C3, c.alpha));
    const float xi = box * 0.25f;
    d->AddLine(ImVec2(x0.x + xi, x0.y + xi), ImVec2(x1.x - xi, x1.y - xi), Color(0x000000, c.alpha), 1.0f * u);
    d->AddLine(ImVec2(x1.x - xi, x0.y + xi), ImVec2(x0.x + xi, x1.y - xi), Color(0x000000, c.alpha), 1.0f * u);
    const ImVec2 p0(w0.x + 4 * u, w1.y - wh * 0.36f), p1(w1.x - 4 * u, w1.y - 4 * u);
    d->AddRectFilled(p0, p1, Color(0xFFFFFF, c.alpha));
    d->AddLine(p0, ImVec2(p1.x, p0.y), Color(0x808080, c.alpha), 1.0f * u);
    const int blocks = int(std::fmod(t * 4.0f, 14.0f));
    const float bw = (p1.x - p0.x - 2 * u) / 10;
    for (int i = 0; i < std::min(blocks, 10); ++i)
      d->AddRectFilled(ImVec2(p0.x + 1.2f * u + float(i) * bw, p0.y + 1.2f * u),
                       ImVec2(p0.x + 1.2f * u + float(i + 1) * bw - 0.8f * u, p1.y - 1.2f * u), Color(0x000080, c.alpha));
  }
  for (float y = c.min.y; y < c.max.y; y += 3 * s)
    d->AddRectFilled(ImVec2(c.min.x, y), ImVec2(c.max.x, y + 1.0f * s), IM_COL32(0, 0, 0, int(28 * c.alpha)));
  Scrim(c, 0x1C0A3C, 0.55f);
  d->PopClipRect();
  Edge(c, 0xFF71CE, 0.55f);
}

// Northern Lights, after aurora photographs over snow: an indigo night going blue to the horizon
// with a pink glow low on one side, curtains with a bright yellow-green foot, green rays rising and
// violet tops, stars, a moonlit snowfield and a dark tree line with a few spruces.
void NorthernLights(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), u = st.u, a = c.alpha * 0.97f;
  const float shore = c.max.y - 13 * u;
  VGradient(d, c.min, ImVec2(c.max.x, shore), Color(0x0A0826, a), Color(0x1C2E78, a));
  d->PushClipRect(c.min, c.max, true);
  Glow(d, ImVec2(c.HasFocus() ? c.focus_min.x : st.x0, shore), 80 * u, 26 * u, 0xE0609A, c.alpha * 0.45f);
  for (int i = 0; i < 36; ++i) {
    const float tw = 0.35f + 0.35f * std::sin(t * (1.5f + 2 * Hash(i, 80)) + 6.28f * Hash(i, 81));
    d->AddCircleFilled(ImVec2(c.min.x + w * Hash(i, 82), c.min.y + h * 0.75f * Hash(i, 83)), (0.5f + 0.8f * Hash(i, 84)) * s,
                       Color(0xFFFFFF, c.alpha * tw), 6);
  }
  // Curtains: strips whose foot rides slow waves. Each strip: violet fading in from nothing at the
  // top, green rays below it, a bright yellow-green foot, a short glow under it. Strips vary in
  // brightness (the rays) and are brightest round the scenery.
  const Scene sc(c);
  sc.Bloom(66, -25, 26, 22, 0xE8F0FF, 0.5f), sc.Dot(66, -25, 6.4f, 0xFFFBEA, 1, 24), sc.Dot(69, -26.6f, 5.6f, 0x141A52, 1, 22);
  struct Strip {
    float top, mid, lip, foot, al;
  };
  const float step = std::max(6 * s, 2.0f);
  for (int band = 0; band < 2; ++band) {
    const auto strip = [&](float x) {
      const float xn = (x - c.min.x) / w;
      const float foot = c.min.y + h * (band == 0 ? 0.68f : 0.42f) + std::sin(xn * (6 + 3 * float(band)) + t * (0.5f + 0.2f * float(band))) * 8 * u +
                         std::sin(xn * 17 - t * 1.0f) * 2.5f * u;
      const float tall = (40 + 16 * std::sin(xn * 9 + t * 0.8f + float(band))) * u;
      const float close = c.bare ? 0.85f : std::clamp(1.0f - std::fabs(x - st.fx) / std::max(st.x1 - st.x0, 1.0f), 0.0f, 1.0f);
      const float rays = 0.5f + 0.5f * (0.5f + 0.5f * std::sin(xn * 95 + 3 * std::sin(xn * 17 + t * 0.5f) + t * 0.8f));
      return Strip{foot - tall, foot - tall * 0.45f, foot - 3.0f * u, foot, c.alpha * (0.22f + 0.72f * close) * rays * (band == 0 ? 1.0f : 0.65f)};
    };
    Strip l = strip(c.min.x);
    for (float x = c.min.x; x < c.max.x; x += step) {
      const Strip r = strip(x + step);
      const float x1 = x + step;
      const auto quad = [&](float l0, float r0, float r1, float l1, uint32_t top, float ta, uint32_t bottom, float ba) {
        GradientQuad(d, ImVec2(x, l0), ImVec2(x1, r0), ImVec2(x1, r1), ImVec2(x, l1), Color(top, l.al * ta), Color(top, r.al * ta), Color(bottom, r.al * ba), Color(bottom, l.al * ba));
      };
      quad(l.top, r.top, r.mid, l.mid, 0xC05CFF, 0, 0x7A7CFF, 0.45f);
      quad(l.mid, r.mid, r.lip, l.lip, 0x7A7CFF, 0.45f, 0x3DFF8A, 0.85f);
      quad(l.lip, r.lip, r.foot, l.foot, 0x3DFF8A, 0.85f, 0xDDFF9A, 1);
      quad(l.foot, r.foot, r.foot + 6 * u, l.foot + 6 * u, 0xB0FF9A, 0.7f, 0x3DFF8A, 0);
      l = r;
    }
  }
  // The snowfield: moonlit blue, the aurora's green on it round the scenery.
  VGradient(d, ImVec2(c.min.x, shore), c.max, Color(0x8A9CCB, c.alpha), Color(0x46507E, c.alpha));
  Glow(d, ImVec2(st.fx, shore + 3 * u), 70 * u, 8 * u, 0x7DFFB0, c.alpha * 0.30f);
  // The far tree line: a dark band of small bumps along the shore.
  for (int i = 0; i < 28; ++i) {
    const float px = c.min.x + w * (float(i) + Hash(i, 87)) / 27, ph = (2 + 3 * Hash(i, 88)) * u;
    d->AddTriangleFilled(ImVec2(px, shore - ph), ImVec2(px + ph * 1.4f, shore + 0.5f), ImVec2(px - ph * 1.4f, shore + 0.5f),
                         Color(0x060A1A, c.alpha));
  }
  // Spruces: tall and narrow, four tiers, snow on the tiers' tips.
  for (int i = 0; i < 9; ++i) {
    const float px = c.min.x + w * (float(i) + 0.6f * Hash(i, 85)) / 9;
    const float base = shore + (3 + 5 * Hash(i, 89)) * u;
    const float ph = (14 + 10 * Hash(i, 86)) * u, pw = ph * 0.26f;
    for (int k = 0; k < 4; ++k) {
      const float top = base - ph + float(k) * ph * 0.2f, spread = pw * (0.5f + 0.22f * float(k));
      d->AddTriangleFilled(ImVec2(px, top), ImVec2(px + spread, top + ph * 0.3f), ImVec2(px - spread, top + ph * 0.3f),
                           Color(0x030714, c.alpha));
      d->AddTriangleFilled(ImVec2(px, top), ImVec2(px + spread * 0.35f, top + ph * 0.1f), ImVec2(px - spread * 0.35f, top + ph * 0.1f),
                           Color(0xC8D4F0, c.alpha * 0.5f));
    }
  }
  // A cabin with somebody home, its light on the snow.
  {
    const float x = 4, y = 28;
    sc.Bloom(x + 1, y + 2, 34, 9, 0xFFB84A, 0.5f), sc.Box(x - 11, y - 9, x + 11, y + 2, 0x1E1420), sc.Shape({{x - 15, y - 8}, {x - 6, y - 18}, {x + 8, y - 18}, {x + 15, y - 8}}, 0xDCE8FF);
    sc.Box(x + 4, y - 24, x + 7.4f, y - 15, 0x1E1420), sc.Box(x - 7.6f, y - 6, x - 1.6f, y - 1, 0xFFD27A), sc.Box(x + 3, y - 6, x + 8, y + 2, 0x5A3A2A), sc.Line(x - 4.6f, y - 6, x - 4.6f, y - 1, 0x1E1420, 1, 0.8f);
    for (int i = 0; i < 3; ++i) {
      const float f = std::fmod(t * 0.25f + float(i) / 3, 1.0f);
      sc.Bloom(x + 6 + 9 * f, y - 25 - 14 * f, 3 + 5 * f, 2.4f + 4 * f, 0xC8D4F0, 0.55f * (1 - f));
    }
  }
  Scrim(c, 0x0A0826, 0.35f);
  d->PopClipRect();
  Edge(c, 0x7DFFB0, 0.4f);
}

// Goal Light, after the beacon over the glass behind an NHL net: a dark arena, the glass's panels
// and its top rail, the red goal frame and its white mesh, and the red lamp on the rail spinning:
// a ribbed red lens with a reflector turning inside, its beam sweeping round, the whole card
// flushing red each time it faces you.
void GoalLight(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time);
  float u = st.u;
  const bool focus = c.HasFocus();
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x0E0A12, c.alpha * 0.97f), Color(0x22080E, c.alpha * 0.97f),
                             Color(0x1A060A, c.alpha * 0.97f), Color(0x08040A, c.alpha * 0.97f));
  d->PushClipRect(c.min, c.max, true);
  const float a = t * 4.2f;
  const float facing = std::pow(std::max(0.0f, std::sin(a)), 6.0f);
  const float rail = c.min.y + h * 0.50f;
  const Scene sc(c);
  // The crowd on its feet behind the glass, lit by the lamp as it comes round.
  for (int row = 0; row < 2; ++row)
    for (int i = 0; i < 26; ++i) {
      const float x = sc.Left() + (sc.Right() - sc.Left()) * (float(i) + 0.5f * float(row) + 0.3f * Hash(i, 91 + row)) / 25, jump = 3.2f * std::fabs(std::sin(t * 5 + 6 * Hash(i, 93 + row))), y = -16 + 10 * float(row) - jump;
      const uint32_t dark = Mix(row ? 0x2A0A12 : 0x1C0810, 0xC02838, 0.15f + 0.5f * facing);
      sc.Dot(x, y, 2.9f, dark, 1, 10), sc.Box(x - 3.6f, y + 2.4f, x + 3.6f, 0.5f, dark, 1, 1.8f);
      if (Hash(i, 95 + row) > 0.35f) sc.Line(x - 2.6f, y + 4, x - 5, y - 6, dark, 1, 1.7f), sc.Line(x + 2.6f, y + 4, x + 5, y - 6, dark, 1, 1.7f);
    }
  // The glass: panel seams and a light streak sliding across, the top rail.
  for (int i = -6; i <= 6; ++i) {
    const float x = st.fx + float(i) * 44 * u;
    d->AddRectFilled(ImVec2(x, rail), ImVec2(x + 1.2f * u, c.max.y), Color(0xA0B0C0, c.alpha * 0.14f));
  }
  {
    const float sx = c.min.x + std::fmod(t * 30 * u, w + 60 * u) - 30 * u;
    d->AddQuadFilled(ImVec2(sx, rail), ImVec2(sx + 8 * u, rail), ImVec2(sx - 10 * u, c.max.y), ImVec2(sx - 18 * u, c.max.y),
                     Color(0xFFFFFF, c.alpha * 0.05f));
  }
  d->AddRectFilledMultiColor(ImVec2(c.min.x, rail - 1.5f * u), ImVec2(c.max.x, rail + 1.5f * u), Color(0x9A9AA4, c.alpha),
                             Color(0x9A9AA4, c.alpha), Color(0x3A3A42, c.alpha), Color(0x3A3A42, c.alpha));
  // The goal: a red frame low in front, white mesh inside it.
  {
    const float gw = focus ? (c.focus_max.x - c.focus_min.x) * 0.48f : 34 * u, top = c.min.y + h * 0.70f;
    const ImVec2 g0(st.fx - gw, top), g1(st.fx + gw, c.max.y + 2 * u);
    d->PushClipRect(g0, g1, true);
    d->AddRectFilled(g0, g1, Color(0x000000, c.alpha * 0.35f));
    for (int i = -12; i <= 12; ++i) {
      const float x = st.fx + float(i) * 5 * u;
      d->AddLine(ImVec2(x - 12 * u, g1.y), ImVec2(x + 12 * u, g0.y), Color(0xFFFFFF, c.alpha * 0.22f), 0.8f * s);
      d->AddLine(ImVec2(x + 12 * u, g1.y), ImVec2(x - 12 * u, g0.y), Color(0xFFFFFF, c.alpha * 0.22f), 0.8f * s);
    }
    d->PopClipRect();
    const float bar = 2.6f * u;
    d->AddRectFilled(ImVec2(g0.x - bar, g0.y - bar), ImVec2(g1.x + bar, g0.y), Color(0xD0102A, c.alpha));
    d->AddRectFilled(ImVec2(g0.x - bar, g0.y), ImVec2(g0.x, g1.y), Color(0xD0102A, c.alpha));
    d->AddRectFilled(ImVec2(g1.x, g0.y), ImVec2(g1.x + bar, g1.y), Color(0xD0102A, c.alpha));
    d->AddRectFilled(ImVec2(g0.x - bar, g0.y - bar), ImVec2(g1.x + bar, g0.y - bar * 0.6f), Color(0xFF8090, c.alpha * 0.6f));
  }
  const ImVec2 lamp(focus ? st.cx : st.fx, rail - 2 * u);
  u *= 1.5f;
  // The flush and the halo, peaking as the beam faces you; two beams sweeping.
  d->AddRectFilled(c.min, c.max, Color(0xFF1A1A, c.alpha * (0.05f + 0.22f * facing)));
  const ImVec2 lens(lamp.x, lamp.y - 9 * u);
  Glow(d, lens, (36 + 60 * facing) * u, (26 + 40 * facing) * u, 0xFF2A2A, c.alpha * (0.35f + 0.5f * facing));
  for (int k = 0; k < 2; ++k) {
    const float side = std::cos(a + float(k) * 3.14159f);
    const float len = side * w * 0.55f, spread = (5 + 10 * std::fabs(std::sin(a))) * u;
    GradientTriangle(d, lens, ImVec2(lens.x + len, lens.y - spread), ImVec2(lens.x + len, lens.y + spread),
                     Color(0xFF4040, c.alpha * 0.45f * std::fabs(side)), Color(0xFF4040, 0));
  }
  // The lamp: a black housing on the rail, a ribbed red lens with a domed top, the reflector's
  // bright stripe moving across it as it turns.
  d->AddRectFilled(ImVec2(lamp.x - 9 * u, lamp.y - 3 * u), ImVec2(lamp.x + 9 * u, lamp.y + 1 * u), Color(0x16161A, c.alpha));
  const float lw = 7 * u, l0 = lamp.y - 15 * u, l1 = lamp.y - 3 * u;
  const uint32_t red = Mix(0x9A0A14, 0xFF3A3A, facing);
  d->AddRectFilledMultiColor(ImVec2(lamp.x - lw, l0), ImVec2(lamp.x + lw, l1), Color(Mix(red, 0x000000, 0.35f), c.alpha),
                             Color(red, c.alpha), Color(red, c.alpha), Color(Mix(red, 0x000000, 0.35f), c.alpha));
  d->PathArcTo(ImVec2(lamp.x, l0), lw, 3.14159f, 6.28318f, 16);
  d->PathFillConvex(Color(Mix(red, 0x000000, 0.15f), c.alpha));
  const float beam_x = lamp.x + std::cos(a) * lw * 0.75f;
  if (std::sin(a) > -0.2f) {
    const float bright = std::clamp(std::sin(a) + 0.2f, 0.0f, 1.0f);
    d->AddRectFilledMultiColor(ImVec2(beam_x - 2 * u, l0 - 2 * u), ImVec2(beam_x + 2 * u, l1),
                               Color(0xFFE0C0, c.alpha * bright), Color(0xFFE0C0, c.alpha * bright),
                               Color(0xFF8060, c.alpha * bright * 0.6f), Color(0xFF8060, c.alpha * bright * 0.6f));
  }
  for (int k = -2; k <= 2; ++k)
    d->AddRectFilled(ImVec2(lamp.x + float(k) * lw * 0.38f - 0.4f * u, l0), ImVec2(lamp.x + float(k) * lw * 0.38f + 0.4f * u, l1),
                     Color(0x000000, c.alpha * 0.25f));
  d->AddRectFilled(ImVec2(lamp.x - lw * 0.7f, l0 - lw * 0.2f), ImVec2(lamp.x - lw * 0.45f, l1 - 2 * u), Color(0xFFFFFF, c.alpha * 0.35f));
  if (c.font && !focus) {
    // The word either side of the net, along the boards.
    for (const float side : {-1.0f, 1.0f}) sc.Text("GOAL!", side * 78, 20, 24, 0xFF4A4A, 0.25f + 0.75f * facing);
  }
  constexpr uint32_t kHats[] = {0x1B4FA8, 0xF0C020, 0xF4F4F4, 0x2A8A5A, 0xE85A1E};
  for (int i = 0; i < 9; ++i) {  // a hat trick, then
    const ImVec2 p = sc.Falling(i, 24, 5, 96);
    const float turn = 2.2f * std::sin(t * 1.6f + float(i));
    sc.ShapeAt({{-4, 1}, {-3.8f, -1.6f}, {-1.6f, -3.6f}, {1.6f, -3.6f}, {3.6f, -1.4f}, {4, 0.4f}, {8, 0.8f}, {8, 1.8f}}, p.x, p.y, 1, turn, i % 2 ? 1.0f : -1.0f, kHats[i % 5]);
  }
  Scrim(c, 0x08040A, 0.40f);
  d->PopClipRect();
  Edge(c, Mix(0x801018, 0xFF5050, facing), 0.5f + 0.5f * facing);
}

// Piracy Screen (secret: the Konami code in the menus, online/client/profile/konami.h): the "anti-piracy screen" clip
// itself, a frame of it (PictureOf). The face goes where the background's centrepiece goes; the
// frame's dark edges fade into black across the rest of the card. It opens as the clip does, zoomed
// in and blurred, settling in over a second and a half; then a slow breath and the red of the eyes
// pulsing.
void PiracyScreen(const Canvas& c) {
  const float h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), a = c.alpha;
  const bool focus = c.HasFocus();
  d->AddRectFilled(c.min, c.max, Color(0x000000, a));
  ImVec2 px;
  const ImTextureID tex = PictureOf(Picture::kPiracyScreen, &px);
  d->PushClipRect(c.min, c.max, true);
  if (tex && px.y > 0) {
    const float settle = std::clamp(t / 1.6f, 0.0f, 1.0f), left = (1 - settle) * (1 - settle);
    const float zoom = 1.0f + 0.45f * left + 0.025f * (1 - std::cos(t * 0.8f));
    const float fh = (focus ? (c.focus_max.y - c.focus_min.y) : h) * 1.12f * zoom, fw = fh * px.x / px.y;
    // The face (between the eyes, over the nose) is at (0.47, 0.42) of the frame.
    const ImVec2 at(st.fx, focus ? st.cy : c.min.y + h * 0.5f);
    const ImVec2 p0(at.x - fw * 0.47f, at.y - fh * 0.42f), p1(p0.x + fw, p0.y + fh);
    const float bright = 0.35f + 0.65f * settle;
    d->AddImage(tex, p0, p1, ImVec2(0, 0), ImVec2(1, 1), Color(0xFFFFFF, a * bright));
    // The opening blur: copies spread round it, gone as it settles.
    if (left > 0.01f)
      for (int k = 0; k < 6; ++k) {
        const float ang = 6.2832f * float(k) / 6, r = 10 * st.u * left;
        const ImVec2 o(std::cos(ang) * r, std::sin(ang) * r);
        d->AddImage(tex, ImVec2(p0.x + o.x, p0.y + o.y), ImVec2(p1.x + o.x, p1.y + o.y), ImVec2(0, 0), ImVec2(1, 1),
                    Color(0xFFFFFF, a * 0.30f * left));
      }
    // The eyes' red, pulsing (additive-looking: a soft red glow over each).
    const float pulse = 0.5f + 0.5f * std::sin(t * 2.4f);
    for (const float ex : {0.367f, 0.573f})
      Glow(d, ImVec2(p0.x + fw * ex, p0.y + fh * 0.37f), fw * 0.035f, fh * 0.04f, 0xFF2010, a * settle * 0.35f * pulse);
    // The frame's edges into black.
    const float edge = fw * 0.10f;
    const ImU32 on = Color(0x000000, a), off = Color(0x000000, 0);
    d->AddRectFilledMultiColor(p0, ImVec2(p0.x + edge, p1.y), on, off, off, on);
    d->AddRectFilledMultiColor(ImVec2(p1.x - edge, p0.y), p1, off, on, on, off);
  }
  // It is a tape: scan lines, a band of lost tracking rolling up it, the player's own lettering.
  const Scene sc(c);
  for (float y = -37; y < 37; y += 2.4f) sc.Box(sc.Left(), y, sc.Right(), y + 0.9f, 0x000000, 0.35f);
  const float roll = 44 - std::fmod(t * 23, 96.0f);
  for (int i = 0; i < 26; ++i) {
    const float x = sc.Across(Hash(i + int(t * 14) * 26, 97)), y = roll + 7 * Hash(i + int(t * 14) * 26, 98);
    sc.Box(x, y, x + 4 + 20 * Hash(i, 99), y + 0.8f, 0xFFFFFF, 0.35f);
  }
  sc.Fade(sc.Left(), roll, sc.Right(), roll + 8, 0xC8D4FF, 0xC8D4FF, 0.05f, 0.16f);
  if (!focus) {
    char clock[24];
    std::snprintf(clock, sizeof(clock), "SP 0:%02d:%02d", int(t) / 60 % 60, int(t) % 60);
    if (std::fmod(t, 1.0f) < 0.7f) sc.Tri({-88, -31}, {-88, -23}, {-81, -27}, 0xFFFFFF, 0.9f), sc.Text("PLAY", -67, -27, 9, 0xFFFFFF, 0.9f);
    sc.Text(clock, 74, 28, 8.4f, 0xFFFFFF, 0.8f);
  }
  Scrim(c, 0x000000, 0.55f);
  d->PopClipRect();
  Edge(c, 0x8A1010, 0.5f);
}

// Every background, by id. Append new ones; never rename or reuse an id.
// Challenges climb from a first evening's play to a season's.
constexpr const char* kRedeem = "Redeem a random card in the launcher every 5 EASHL games";
constexpr Background kBackgrounds[] = {
    {"classic", "Classic", Classic, "", Stat::kNone, 0},
    {"frozen_pond", "Frozen Pond", FrozenPond, "Play 25 EASHL games", Stat::kGames, 25},
    {"retro_arcade", "Retro Arcade", RetroArcade, "Score 25 EASHL goals", Stat::kGoals, 25},
    {"neon", "Neon", Neon, "Get 50 EASHL assists", Stat::kAssists, 50},
    {"zamboni", "Zamboni", Zamboni, "Win 50 EASHL games", Stat::kWins, 50},
    {"broadcast", "Broadcast", Broadcast, "Reach 150 EASHL points", Stat::kPoints, 150},
    {"tournament_champion", "Tournament Champion", TournamentChampion, "Win a RinkSide tournament",
     Stat::kGranted, 1},
    // The internet's own looks, for climbing the player level.
    {"frutiger_aero", "Frutiger Aero", FrutigerAero, "Reach player level 10", Stat::kLevel, 10},
    {"frutiger_metro", "Frutiger Metro", FrutigerMetro, "Reach player level 20", Stat::kLevel, 20},
    {"y2k_chrome", "Y2K Chrome", Y2kChrome, "Reach player level 35", Stat::kLevel, 35},
    {"vaporwave", "Vaporwave", Vaporwave, "Reach player level 50", Stat::kLevel, 50},
    {"northern_lights", "Northern Lights", NorthernLights, "Play 100 EASHL games", Stat::kGames, 100},
    {"goal_light", "Goal Light", GoalLight, "Score 100 EASHL goals", Stat::kGoals, 100},
    // Secret: not listed anywhere until unlocked (online/client/profile/konami.h).
    {"piracy_screen", "Piracy Screen", PiracyScreen, "", Stat::kSecret, 1},
    // At random, one for every five EASHL games, redeemed in the launcher (nhl_card_drops.h).
    {"duck_pond", "Duck Pond", DuckPond, kRedeem, Stat::kRandom, 1},
    {"shark_week", "Shark Week", SharkWeek, kRedeem, Stat::kRandom, 1},
    {"space_cat", "Space Cat", SpaceCat, kRedeem, Stat::kRandom, 1},
    {"penguin_slide", "Penguin Slide", PenguinSlide, kRedeem, Stat::kRandom, 1},
    {"angry_goose", "Angry Goose", AngryGoose, kRedeem, Stat::kRandom, 1},
    {"octo_toss", "Octo Toss", OctoToss, kRedeem, Stat::kRandom, 1},
    {"capybara_spa", "Capybara Spa", CapybaraSpa, kRedeem, Stat::kRandom, 1},
    {"dino_skate", "Dino Skate", DinoSkate, kRedeem, Stat::kRandom, 1},
    {"jellyfish_drift", "Jellyfish Drift", JellyfishDrift, kRedeem, Stat::kRandom, 1},
    {"crab_rave", "Crab Rave", CrabRave, kRedeem, Stat::kRandom, 1},
    {"koi_pond", "Koi Pond", KoiPond, kRedeem, Stat::kRandom, 1},
    {"trash_panda", "Trash Panda", TrashPanda, kRedeem, Stat::kRandom, 1},
    {"yeti_sighting", "Yeti Sighting", YetiSighting, kRedeem, Stat::kRandom, 1},
    {"pizza_party", "Pizza Party", PizzaParty, kRedeem, Stat::kRandom, 1},
    {"donut_shop", "Donut Shop", DonutShop, kRedeem, Stat::kRandom, 1},
    {"ramen_night", "Ramen Night", RamenNight, kRedeem, Stat::kRandom, 1},
    {"sushi_train", "Sushi Train", SushiTrain, kRedeem, Stat::kRandom, 1},
    {"movie_night", "Movie Night", MovieNight, kRedeem, Stat::kRandom, 1},
    {"maple_stack", "Maple Stack", MapleStack, kRedeem, Stat::kRandom, 1},
    {"beam_me_up", "Beam Me Up", BeamMeUp, kRedeem, Stat::kRandom, 1},
    {"potion_lab", "Potion Lab", PotionLab, kRedeem, Stat::kRandom, 1},
    {"ghost_party", "Ghost Party", GhostParty, kRedeem, Stat::kRandom, 1},
    {"disco_fever", "Disco Fever", DiscoFever, kRedeem, Stat::kRandom, 1},
    {"kaiju_attack", "Kaiju Attack", KaijuAttack, kRedeem, Stat::kRandom, 1},
    {"pixel_quest", "Pixel Quest", PixelQuest, kRedeem, Stat::kRandom, 1},
    {"pinball", "Pinball", Pinball, kRedeem, Stat::kRandom, 1},
    {"claw_machine", "Claw Machine", ClawMachine, kRedeem, Stat::kRandom, 1},
    {"bubble_hockey", "Bubble Hockey", BubbleHockey, kRedeem, Stat::kRandom, 1},
    {"lava_lamp", "Lava Lamp", LavaLamp, kRedeem, Stat::kRandom, 1},
    {"mixtape", "Mixtape", Mixtape, kRedeem, Stat::kRandom, 1},
    {"flying_toast", "Flying Toast", FlyingToast, kRedeem, Stat::kRandom, 1},
    {"screensaver", "Screensaver", Screensaver, kRedeem, Stat::kRandom, 1},
    {"cherry_blossom", "Cherry Blossom", CherryBlossom, kRedeem, Stat::kRandom, 1},
    {"campfire", "Campfire", Campfire, kRedeem, Stat::kRandom, 1},
    {"thunderstorm", "Thunderstorm", Thunderstorm, kRedeem, Stat::kRandom, 1},
    {"great_wave", "Great Wave", GreatWave, kRedeem, Stat::kRandom, 1},
    {"snow_globe", "Snow Globe", SnowGlobe, kRedeem, Stat::kRandom, 1},
    {"hot_air_balloons", "Hot Air Balloons", HotAirBalloons, kRedeem, Stat::kRandom, 1},
    {"comic_pow", "Comic Pow", ComicPow, kRedeem, Stat::kRandom, 1},
    {"chalk_talk", "Chalk Talk", ChalkTalk, kRedeem, Stat::kRandom, 1},
};

}  // namespace

const Background* All(size_t* count) {
  *count = std::size(kBackgrounds);
  return kBackgrounds;
}

const Background& Find(std::string_view id) {
  for (const auto& b : kBackgrounds)
    if (id == b.id) return b;
  for (const auto& b : kBackgrounds)
    if (kDefault == b.id) return b;
  return kBackgrounds[0];
}

int ProgressOf(const Background& b, const Progress& p) {
  switch (b.stat) {
    case Stat::kGoals: return p.goals;
    case Stat::kAssists: return p.assists;
    case Stat::kPoints: return p.points;
    case Stat::kGames: return p.games;
    case Stat::kWins: return p.wins;
    case Stat::kLevel: return std::max(p.level, 0);
    default: return 0;
  }
}

namespace {
// What the match server keeps about your backgrounds (GET /api/card-backgrounds): fetched when
// first asked for, again after a minute and after each equip, on a thread of its own.
struct ServerState {
  std::mutex mutex;
  bool known = false, fetching = false;
  std::chrono::steady_clock::time_point at{};
  std::string user;      // whose state this is
  std::string equipped;  // as the server has it
  std::unordered_map<std::string, bool> unlocked;
  std::string pending;   // an equip on its way
  std::string error;     // why the last equip didn't take ("" when it did)
  // Settings to write, on the UI thread (Equipped()): the settings file is read, changed and
  // written whole, so the workers leave it to the thread that saves the others.
  std::vector<std::pair<std::string, std::string>> to_save;
  bool synced = false, synced_read = false;  // scorer_card_bg_synced, read on the UI thread
};
ServerState& State() {
  static ServerState s;
  return s;
}

void Refresh(bool force) {
  ServerState& s = State();
  const std::string me = nhl::account::Username();
  {
    std::lock_guard lock(s.mutex);
    if (!s.synced_read) {
      s.synced_read = true;
      s.synced = nhl::LoadString("scorer_card_bg_synced", "") == "1";
    }
    if (s.user != me) {  // signed in as someone else: forget the last one's
      s.user = me;
      s.known = false;
      s.equipped.clear();
      s.unlocked.clear();
      s.error.clear();
      force = true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (me.empty() || s.fetching || (!force && now - s.at < std::chrono::seconds(60))) return;
    s.fetching = true;
    s.at = now;
  }
  const std::string local = nhl::LoadString("scorer_card_bg", std::string(kDefault));
  std::thread([me, local] {
    const auto got = nhl::account::FetchCardBackgrounds();
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    s.fetching = false;
    if (!got || s.user != me) return;
    s.known = true;
    s.equipped = got->equipped;
    s.unlocked.clear();
    for (const auto& e : got->list) s.unlocked[e.id] = e.unlocked;
    // Before the server kept them, the choice was only in the settings file: the first time,
    // give the server that one if it agrees it's unlocked. After that the file follows the server.
    const bool synced = s.synced;
    if (!synced) {
      s.synced = true;
      s.to_save.emplace_back("scorer_card_bg_synced", "1");
    }
    if (!synced && s.pending.empty() && local != s.equipped && s.unlocked[local]) {
      s.pending = local;
      std::thread([local] {
        const std::string error = nhl::account::EquipCardBackground(local);
        REXLOG_INFO("[scorer-card] server equip {} (kept from before): {}", local, error.empty() ? "ok" : error);
        ServerState& s = State();
        std::lock_guard lock(s.mutex);
        s.pending.clear();
        if (error.empty()) s.equipped = local;
        else s.to_save.emplace_back("scorer_card_bg", s.equipped);
      }).detach();
    } else if (local != s.equipped) {
      s.to_save.emplace_back("scorer_card_bg", s.equipped);
    }
  }).detach();
}
}  // namespace

uint32_t PictureColorOf(std::string_view gamertag) {
  const auto pic = nhl::lobby_pictures::PictureForName(std::string(gamertag));
  if (!pic || pic->rgba.size() < 4) return kNoPicture;
  static std::mutex mutex;
  static std::unordered_map<std::string, uint32_t> colours;  // by picture address
  std::lock_guard lock(mutex);
  auto it = colours.find(pic->url);
  if (it == colours.end()) {
    if (colours.size() > 256) colours.clear();
    it = colours.emplace(pic->url, MainColor(pic->rgba.data(), pic->rgba.size() / 4)).first;
  }
  return it->second;
}

bool Unlocked(const Background& b, const Progress& p) {
  if (b.stat == Stat::kNone) return true;
  {  // The server decides once it has answered (its own grants included).
    Refresh(false);
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    if (s.known) {
      const auto it = s.unlocked.find(b.id);
      return it != s.unlocked.end() && it->second;
    }
  }
  // Until then: the grants on your profile, then the challenge against your line.
  for (const auto& id : p.granted)
    if (id == b.id) return true;
  if (b.stat == Stat::kGranted || b.stat == Stat::kSecret || b.stat == Stat::kRandom) return false;
  return p.known && ProgressOf(b, p) >= b.need;
}

std::string Equipped() {
  Refresh(false);
  ServerState& s = State();
  std::vector<std::pair<std::string, std::string>> save;
  {
    std::lock_guard lock(s.mutex);
    save.swap(s.to_save);
  }
  for (const auto& [key, value] : save) nhl::SaveSetting(key, value);
  std::lock_guard lock(s.mutex);
  if (!s.pending.empty()) return s.pending;
  // The server's (kept in the settings file too, for when it can't be reached).
  if (s.known) return s.equipped;
  return nhl::LoadString("scorer_card_bg", std::string(kDefault));
}

void Equip(std::string_view id) {
  const std::string want(id);
  {
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    s.pending = want;
    s.error.clear();
  }
  std::thread([want] {
    const std::string error = nhl::account::EquipCardBackground(want);
    if (error.empty()) nhl::name_tags::Forget(nhl::account::Username());  // your profile shows it to everyone
    REXLOG_INFO("[scorer-card] server equip {}: {}", want, error.empty() ? "ok" : error);
    {
      ServerState& s = State();
      std::lock_guard lock(s.mutex);
      s.pending.clear();
      s.error = error;
      if (error.empty()) {
        s.equipped = want;
        s.to_save.emplace_back("scorer_card_bg", want);
      }
    }
    Refresh(true);
  }).detach();
}

bool Listed(const Background& b, const Progress& p) { return b.stat != Stat::kSecret || Unlocked(b, p); }

namespace {
struct SecretState {
  std::mutex mutex;
  bool busy = false;
  Secret last;
};
SecretState& Secrets() {
  static SecretState s;
  return s;
}
}  // namespace

void UnlockSecret(std::string_view code) {
  SecretState& ss = Secrets();
  {
    std::lock_guard lock(ss.mutex);
    if (ss.busy) return;
    ss.busy = true;
  }
  std::thread([code = std::string(code)] {
    std::string id;
    const std::string error = nhl::account::UnlockCardSecret(code, &id);
    REXLOG_INFO("[scorer-card] secret {}: {}", code, error.empty() ? "unlocked " + id : error);
    if (error.empty() && !id.empty()) {
      ServerState& s = State();
      std::lock_guard lock(s.mutex);
      s.unlocked[id] = true;
    }
    {
      SecretState& ss = Secrets();
      std::lock_guard lock(ss.mutex);
      ss.busy = false;
      ss.last.serial++;
      ss.last.id = error.empty() ? id : "";
      ss.last.error = error;
    }
    if (error.empty()) Refresh(true);
  }).detach();
}

Secret LastSecret() {
  SecretState& ss = Secrets();
  std::lock_guard lock(ss.mutex);
  return ss.last;
}

std::string EquipError() {
  ServerState& s = State();
  std::lock_guard lock(s.mutex);
  return s.error;
}

std::string ForGamertag(std::string_view gamertag) {
  static const std::string forced = [] {
    const char* v = std::getenv("NHL_SCORER_BANNER_BG");
    return std::string(v ? v : "");
  }();
  if (!forced.empty()) return forced;
  // Yours: what you equipped (the menu only lets you equip unlocked ones).
  const std::string me = nhl::account::Username();
  const auto lower = [](std::string_view s) {
    std::string out(s);
    for (auto& ch : out) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return out;
  };
  if (!me.empty() && lower(me) == lower(gamertag)) return std::string(Find(Equipped()).id);
  // Everyone else: the one their profile on the match server names.
  return std::string(Find(nhl::name_tags::CardBackground(gamertag)).id);
}

}  // namespace nhl::ui::scorer_backgrounds
