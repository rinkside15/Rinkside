// The random card backgrounds of places, toys and games (nhl_card_drops.h).

#include "online/client/ui/nhl_card_draw.h"
#include "online/client/ui/nhl_card_drops.h"

namespace nhl::ui::scorer_backgrounds {
namespace {

// A flame standing on (x, y), `h` tall, licking.
void Flame(const Scene& s, float x, float y, float h, float seed) {
  constexpr struct { float k; uint32_t rgb; } kLayers[] = {{1.0f, 0xF0431E}, {0.72f, 0xFF9A2E}, {0.42f, 0xFFF0A0}};
  for (const auto& l : kLayers) {
    const float w = h * 0.36f * l.k, lick = h * 0.12f * std::sin(s.t * 7 + seed + l.k * 3), tall = h * l.k * (1 + 0.08f * std::sin(s.t * 11 + seed));
    ImVec2 pts[15];
    for (int i = 0; i < 15; ++i) {
      const float f = float(i) / 14, side = f < 0.5f ? -1.0f : 1.0f, g = f < 0.5f ? f * 2 : (1 - f) * 2;  // g: 0 foot .. 1 tip
      const float wide = w * std::sin(3.1416f * std::pow(0.12f + 0.88f * g, 0.62f));
      pts[i] = s.P(x + side * wide + lick * g * g, y - tall * g);
    }
    FillShape(s.d, pts, 15, s.C(l.rgb));
  }
}
}  // namespace

// Beam Me Up: a saucer over the farm, and one surprised cow.
void BeamMeUp(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, hover = 1.6f * std::sin(t * 1.4f);
  s.Sky(0x07102E, 0x16305E, 0x2F6A7A, 0.6f);
  s.Stars(40, 10);
  s.Dot(76, -20, 9, 0xF6F1D8, 1, 28), s.Dot(73, -22, 2, 0xD8D0B0, 1, 10), s.Dot(79, -17, 1.5f, 0xD8D0B0, 1, 10);
  s.Wave(17, 3, 150, 0, 0x1E4A3A, 0x0E2A28);
  // Barn, silo, fence.
  s.Shape({{-76, 20}, {-76, 6}, {-70, -1}, {-61, -5}, {-52, -1}, {-46, 6}, {-46, 20}}, 0x8A1E2E), s.Box(-66, 9, -56, 20, 0xE8E0D8), s.Box(-65, 10, -57, 20, 0x5A1420);
  s.Line(-65, 10, -57, 20, 0xE8E0D8, 1, 0.9f), s.Line(-57, 10, -65, 20, 0xE8E0D8, 1, 0.9f);
  s.Box(-44, -4, -36, 20, 0x8A98A8), s.Oval(-40, -4, 4, 3.4f, 0xB8C4D0, 1, 14);
  s.Wave(22, 2, 110, 0, 0x2E6A3E, 0x123A28);
  for (float x = s.Left(); x < s.Right(); x += 11) s.Box(x, 24, x + 1.8f, 33, 0x6A5442);
  s.Box(s.Left(), 26, s.Right(), 27.4f, 0x7E664F), s.Box(s.Left(), 30, s.Right(), 31.2f, 0x7E664F);
  // The beam, rings running up it, the cow turning in it.
  const float top = -17 + hover;
  GradientQuad(s.d, s.P(-9, top), s.P(9, top), s.P(27, 37), s.P(-27, 37), s.C(0xC8FF9A, 0.85f), s.C(0xC8FF9A, 0.85f), s.C(0x7AFF7A, 0.22f), s.C(0x7AFF7A, 0.22f));
  s.Oval(0, 34, 26, 4, 0xC8FF9A, 0.5f, 28);
  for (int i = 0; i < 4; ++i) {
    const float f = std::fmod(t * 0.7f + float(i) / 4, 1.0f), y = 34 - f * (34 - top), w = 26 - f * 17;
    s.Ring(0, y, w, w * 0.16f, 0, 6.2832f, 0xF4FFE0, 0.75f * std::sin(f * 3.1416f), 0.9f, 22);
  }
  {
    const float turn = 0.28f * std::sin(t * 1.3f), cy = 11 + 3 * std::sin(t * 0.9f), cs = std::cos(turn), sn = std::sin(turn);
    const auto at = [&](float x, float y) { return ImVec2(x * cs - y * sn, cy + x * sn + y * cs); };
    const auto blob = [&](float x, float y, float rx, float ry, uint32_t rgb) { const ImVec2 p = at(x, y); s.Tilted(p.x, p.y, rx, ry, turn, rgb, 1, 18); };
    for (const float lx : {-7.0f, -4.0f, 4.5f, 7.5f}) {
      const ImVec2 a = at(lx, 3), b = at(lx + 1.6f * std::sin(t * 6 + lx), 11);
      s.Line(a.x, a.y, b.x, b.y, 0xF4F4F0, 1, 2.2f), s.Dot(b.x, b.y, 1.4f, 0x2A2A30, 1, 8);
    }
    const ImVec2 q0 = at(10, -2), q1 = at(17, -6 + 3 * std::sin(t * 5));
    s.Line(q0.x, q0.y, q1.x, q1.y, 0xF4F4F0, 1, 1), s.Dot(q1.x, q1.y, 1.6f, 0x2A2A30, 1, 8);
    blob(0, 0, 11.5f, 6.6f, 0xF8F8F4), blob(4, -2, 4, 3, 0x26262C), blob(-3.4f, 2, 3, 2.4f, 0x26262C), blob(1, 6, 3, 1.6f, 0xFFB3C0);
    blob(-15.6f, -9, 2.6f, 1.2f, 0x26262C), blob(-7, -9, 2.6f, 1.2f, 0x26262C);
    blob(-11.4f, -6, 5.4f, 5, 0xF8F8F4), blob(-12, -2.6f, 4.4f, 2.8f, 0xFFB3C0);
    const ImVec2 e0 = at(-13.6f, -7.4f), e1 = at(-9.4f, -7.4f), m = at(-12, -2);
    s.Eye(e0.x, e0.y, 1.7f), s.Eye(e1.x, e1.y, 1.7f), s.Dot(m.x, m.y, 1.1f, 0x7A2A3A, 1, 8);
  }
  // The saucer.
  s.Bloom(0, -23 + hover, 46, 18, 0x9AFFB0, 0.45f);
  s.Oval(0, -28 + hover, 13, 8.4f, 0xA8F0FF, 0.85f, 24), s.Oval(-4, -31 + hover, 4, 2.4f, 0xFFFFFF, 0.9f, 12);
  s.Oval(0, -27 + hover, 3.6f, 4.4f, 0x5AC84A, 1, 14), s.Dot(-1.4f, -28 + hover, 1.2f, 0x0A140A, 1, 8), s.Dot(1.4f, -28 + hover, 1.2f, 0x0A140A, 1, 8);
  s.Oval(0, -21 + hover, 31, 6.6f, 0x5E6A80, 1, 34), s.Oval(0, -23 + hover, 28, 4.6f, 0xB8C4D8, 1, 32), s.Oval(0, -24.2f + hover, 21, 2.4f, 0xE8F0FA, 1, 26);
  for (int i = 0; i < 7; ++i) {
    const float f = float(i) / 6 * 2 - 1;
    s.Dot(f * 25, -20 + hover + 2.6f * (1 - f * f), 1.9f, (i + int(t * 5)) % 3 ? 0xFFD24A : 0xFF5A7A, 1, 10);
  }
  s.Finish(0x07102E, 0.55f, 0xC8FF9A);
}

// Potion Lab: three flasks on the boil and a shelf of things best left corked.
void PotionLab(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x1C1030, 0x34204E);
  for (int row = 0; row < 6; ++row)  // stone wall
    for (int i = 0; i < 20; ++i) {
      const float x = s.Left() + float(i) * 25 + (row % 2 ? 12.0f : 0.0f), y = -37 + float(row) * 11;
      if (x < s.Right()) s.Box(x + 0.7f, y + 0.7f, x + 24.3f, y + 10.3f, Mix(0x2A1A44, 0x463060, Hash(i * 7 + row, 161)), 0.9f, 1.6f);
    }
  s.Box(s.Left(), -9, s.Right(), -6, 0x6A4228), s.Box(s.Left(), -6, s.Right(), -5, 0x3A2214);
  constexpr uint32_t kJars[] = {0x5AD8A0, 0xE0567A, 0xF0B83A, 0x6A8CFF, 0xB46AE8};
  for (int i = 0; i < 17; ++i) {  // the shelf: jars and books
    const float x = s.Across(float(i) / 16);
    if (std::fabs(x) < 13) continue;
    if (i % 3 == 0) {
      for (int k = 0; k < 3; ++k) s.Box(x - 6 + 4 * float(k), -22 - 3 * Hash(i + k, 162), x - 2.6f + 4 * float(k), -9, kJars[(i + k) % 5] & 0x8F8F8F, 1, 0.4f);
    } else {
      s.Box(x - 4, -20, x + 4, -9, 0xC8D8E8, 0.35f, 2), s.Box(x - 3.4f, -16, x + 3.4f, -9.6f, kJars[i % 5], 0.9f, 1.4f), s.Box(x - 2.4f, -23, x + 2.4f, -20, 0x9A6A3E, 1, 0.6f);
      if (i % 2) s.Eye(x, -13, 2, std::sin(t + float(i)), 0);
    }
  }
  s.Floor(26, 0x7A4E30, 0x3A2214), s.Line(s.Left(), 26.4f, s.Right(), 26.4f, 0xB07A4A, 0.9f, 0.9f);
  const auto flask = [&](float x, float k, uint32_t rgb, float seed, bool cone) {
    const float base = 29, r = 15 * k, cy = base - r;
    s.Bloom(x, cy, 34 * k, 30 * k, rgb, 0.55f + 0.1f * std::sin(t * 3 + seed));
    const float level = cy + 1.2f * k * std::sin(t * 1.8f + seed);
    ImVec2 pts[24];
    int n = 0;
    if (cone) {
      for (const ImVec2& p : {ImVec2(-3.4f, -34), ImVec2(3.4f, -34), ImVec2(3.4f, -18), ImVec2(15, -3), ImVec2(12, 0), ImVec2(-12, 0), ImVec2(-15, -3), ImVec2(-3.4f, -18)})
        pts[n++] = s.P(x + p.x * k, base + p.y * k);
      FillShape(s.d, pts, n, s.C(0xDCEBFF, 0.26f));
      s.Shape({{x - 9 * k, base - 11 * k}, {x + 9 * k, base - 11 * k}, {x + 14 * k, base - 3 * k}, {x + 11 * k, base - 0.8f}, {x - 11 * k, base - 0.8f}, {x - 14 * k, base - 3 * k}}, rgb);
      s.Oval(x, base - 11 * k, 9 * k, 1.8f * k, Mix(rgb, 0xFFFFFF, 0.45f), 1, 18);
    } else {
      s.Box(x - 3.6f * k, cy - 27 * k, x + 3.6f * k, cy - 10 * k, 0xDCEBFF, 0.30f);
      s.Dot(x, cy, r, 0xDCEBFF, 0.26f, 30);
      for (int i = 0; i < 13; ++i) {  // the liquid: the circle below the level
        const float an = 3.1416f * float(i) / 12;
        pts[n++] = s.P(x + std::cos(an) * r * 0.9f, std::max(cy + std::sin(an) * r * 0.9f, level));
      }
      FillShape(s.d, pts, n, s.C(rgb));
      s.Oval(x, level, r * 0.88f, r * 0.15f, Mix(rgb, 0xFFFFFF, 0.45f), 1, 22);
    }
    for (int i = 0; i < 6; ++i) {
      const float f = std::fmod(t * 0.9f + Hash(i, 163) + seed, 1.0f);
      s.Dot(x + (Hash(i, 164) - 0.5f) * r, base - 3 * k - f * (cone ? 9 : 13) * k, (0.7f + 1.4f * Hash(i, 165)) * k, 0xFFFFFF, 0.65f * (1 - f * 0.5f), 8);
    }
    const float mouth = cone ? base - 34 * k : cy - 27 * k;
    s.Box(x - 5 * k, mouth - 1.6f * k, x + 5 * k, mouth + 1.2f * k, 0xEAF4FF, 0.85f, 1);
    s.Line(x - r * 0.66f, base - r * 0.75f, x - r * 0.30f, base - r * 1.5f, 0xFFFFFF, 0.75f, 1.5f * k);
    for (int i = 0; i < 3; ++i) {  // vapour
      const float f = std::fmod(t * 0.4f + float(i) / 3 + seed, 1.0f);
      s.Bloom(x + 5 * std::sin(t * 1.6f + float(i) * 2 + seed) * f, mouth - 4 - 26 * f, (4 + 8 * f) * k + 1, (4 + 6 * f) * k + 1, Mix(rgb, 0xFFFFFF, 0.35f), 0.55f * std::sin(f * 3.1416f));
    }
  };
  flask(-39, 0.82f, 0xFF5AA8, 2.0f, true), flask(39, 0.78f, 0x4AD8FF, 4.0f, true), flask(0, 1.18f, 0x6AF05A, 0.0f, false);
  s.Shape({{58, 29}, {60, 16}, {64, 16}, {66, 29}}, 0xF4EAD0), Flame(s, 62, 16, 10, 1), s.Bloom(62, 11, 18, 16, 0xFFB03A, 0.5f);
  s.Finish(0x1C1030, 0.55f, 0x9AFF7A);
}

// Ghost Party: the haunted house has cake.
void GhostParty(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x1A0E3E, 0x4A2A86, 0xFF8A5A, 0.68f);
  s.Dot(0, -4, 31, 0xFFE9A8, 1, 44), s.Bloom(0, -4, 62, 50, 0xFFE9A8, 0.4f);
  s.Dot(-11, -12, 5, 0xF0D48A, 0.8f, 16), s.Dot(13, 4, 4, 0xF0D48A, 0.8f, 14);
  // The house, off to the right; windows on.
  s.Shape({{44, 30}, {44, 0}, {40, 0}, {54, -18}, {60, -11}, {60, -26}, {67, -36}, {74, -26}, {74, -6}, {84, -14}, {98, 2}, {94, 2}, {94, 30}}, 0x150A2C);
  for (int i = 0; i < 6; ++i) {
    constexpr float kX[] = {49, 64, 64, 79, 79, 88}, kY[] = {6, -22, -2, 2, 14, 8};
    const float on = 0.6f + 0.4f * std::sin(t * (2 + float(i)) + float(i));
    s.Box(kX[i], kY[i], kX[i] + 6, kY[i] + 8, 0xFFC83A, on, 2.4f), s.Line(kX[i] + 3, kY[i], kX[i] + 3, kY[i] + 8, 0x150A2C, 1, 0.8f);
  }
  s.Wave(26, 2.4f, 90, 0, 0x22123E, 0x10081E);
  for (int i = 0; i < 6; ++i) {  // tombstones
    constexpr float kX[] = {-90, -62, -30, 27, 108, -118};
    s.Box(kX[i] - 5, 18, kX[i] + 5, 32, 0x5A5478, 1, 3.6f), s.Box(kX[i] - 3, 22, kX[i] + 3, 23.2f, 0x2A2444), s.Box(kX[i] - 2, 25, kX[i] + 2, 26, 0x2A2444);
  }
  for (int i = 0; i < 7; ++i) {  // bats
    const float x = s.Across(Hash(i, 171)) + 12 * std::sin(t * 0.7f + float(i)), y = -30 + 22 * Hash(i, 172) + 3 * std::sin(t * 1.7f + float(i)), f = 2.4f * std::sin(t * 13 + float(i));
    s.Shape({{x, y + 1.4f}, {x - 2.4f, y}, {x - 7, y - f}, {x - 4.4f, y + 2}, {x, y + 3.4f}, {x + 4.4f, y + 2}, {x + 7, y - f}, {x + 2.4f, y}}, 0x150A2C);
  }
  const auto ghost = [&](float x, float y, float k, uint32_t hat, float seed) {
    y += 3 * k * std::sin(t * 1.8f + seed), x += 2 * std::sin(t * 0.9f + seed);
    s.Bloom(x, y - 8 * k, 26 * k, 28 * k, 0xBFE4FF, 0.45f);
    ImVec2 pts[27];
    int n = 0;
    for (int i = 0; i < 13; ++i) {
      const float an = 3.1416f + 3.1416f * float(i) / 12;
      pts[n++] = s.P(x + std::cos(an) * 14 * k, y - 10 * k + std::sin(an) * 14 * k);
    }
    for (int i = 0; i < 13; ++i) {  // the hem, rippling
      const float f = float(i) / 12;
      pts[n++] = s.P(x + (15 - 30 * f) * k, y + (14 + 3.2f * std::sin(f * 18.85f + t * 5 + seed)) * k);
    }
    FillShape(s.d, pts, n, s.C(0xF6FAFF, 0.96f));
    s.Oval(x + 6 * k, y + 1 * k, 5.4f * k, 10 * k, 0xBFD4F4, 0.45f, 16);
    s.Tilted(x - 15 * k, y - 4 * k, 5 * k, 3 * k, -0.6f + 0.4f * std::sin(t * 4 + seed), 0xF6FAFF), s.Tilted(x + 15 * k, y - 4 * k, 5 * k, 3 * k, 0.6f - 0.4f * std::sin(t * 4 + seed), 0xF6FAFF);
    s.Oval(x - 5 * k, y - 11 * k, 2.3f * k, 3.4f * k, 0x1E1838, 1, 14), s.Oval(x + 5 * k, y - 11 * k, 2.3f * k, 3.4f * k, 0x1E1838, 1, 14);
    s.Dot(x - 5.6f * k, y - 12.4f * k, 0.8f * k, 0xFFFFFF, 1, 6), s.Dot(x + 4.4f * k, y - 12.4f * k, 0.8f * k, 0xFFFFFF, 1, 6);
    s.Oval(x, y - 4 * k, 2.6f * k, 3 * k, 0x1E1838, 1, 12), s.Oval(x, y - 2.6f * k, 1.7f * k, 1.4f * k, 0xFF7A9A, 1, 8);
    s.Oval(x - 9 * k, y - 6.4f * k, 2.3f * k, 1.3f * k, 0xFFA8C0, 0.9f, 8), s.Oval(x + 9 * k, y - 6.4f * k, 2.3f * k, 1.3f * k, 0xFFA8C0, 0.9f, 8);
    s.Shape({{x - 6.4f * k, y - 21.6f * k}, {x + 6.4f * k, y - 21.6f * k}, {x + 2 * k, y - 36 * k}}, hat);
    s.Shape({{x - 4 * k, y - 26 * k}, {x + 5.4f * k, y - 25 * k}, {x + 4.4f * k, y - 28.4f * k}, {x - 1.8f * k, y - 29.6f * k}}, 0xFFFFFF, 0.85f);
    s.Dot(x + 2 * k, y - 36 * k, 2.3f * k, 0xFFE24A, 1, 10);
  };
  ghost(-46, 12, 0.66f, 0x4AD8FF, 1.4f), ghost(44, 16, 0.6f, 0x8AF05A, 3.1f), ghost(0, 14, 1.18f, 0xFF4A8A, 0);
  constexpr uint32_t kConfetti[] = {0xFFE24A, 0x4AD8FF, 0xFF6AA8, 0x8AF05A};
  for (int i = 0; i < 26; ++i) {
    const ImVec2 p = s.Falling(i, 16, 4, 470);
    s.ShapeAt({{-1.5f, -0.8f}, {1.5f, -0.8f}, {1.5f, 0.8f}, {-1.5f, 0.8f}}, p.x, p.y, 1, t * 3 + float(i), 1, kConfetti[i % 4], 0.95f);
  }
  s.Finish(0x1A0E3E, 0.55f, 0xFFB03A);
}

// Disco Fever: the mirror ball over a floor that lights up under nobody's feet.
void DiscoFever(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  constexpr uint32_t kLights[] = {0xFF3A9A, 0x3AD8FF, 0xFFD23A, 0x8A5AFF, 0x4AF08A};
  s.Sky(0x1C0638, 0x3E0E5A);
  for (int i = 0; i < 8; ++i) {  // beams
    const float an = 1.5708f + 1.35f * std::sin(t * 0.5f + float(i) * 0.785f);
    GradientTriangle(s.d, s.P(0, -8), s.P(std::cos(an - 0.09f) * 200, -8 + std::sin(an - 0.09f) * 200), s.P(std::cos(an + 0.09f) * 200, -8 + std::sin(an + 0.09f) * 200),
                     s.C(kLights[i % 5], 0.6f), s.C(kLights[i % 5], 0));
    GradientTriangle(s.d, s.P(0, -8), s.P(std::cos(-an * 0.6f + float(i) * 0.5f - 0.05f) * 260, -8 - std::fabs(std::sin(an)) * 90 + 30 * float(i % 3)),
                     s.P(std::cos(-an * 0.6f + float(i) * 0.5f + 0.05f) * 260, 4 - std::fabs(std::sin(an)) * 90 + 30 * float(i % 3)), s.C(kLights[(i + 2) % 5], 0.4f), s.C(kLights[(i + 2) % 5], 0));
  }
  // The floor: tiles in perspective, changing on the beat.
  const int beat = int(t * 2.2f);
  for (int r = 0; r < 4; ++r) {
    const float f0 = float(r) / 4, f1 = float(r + 1) / 4, y0 = 18 + 20 * f0 * (0.5f + 0.5f * f0), y1 = 18 + 20 * f1 * (0.5f + 0.5f * f1);
    const float k0 = 14 + 15 * f0 * (0.5f + 0.5f * f0), k1 = 14 + 15 * f1 * (0.5f + 0.5f * f1);
    for (int i = -11; i < 11; ++i) {
      const float on = Hash((i + 40) * 5 + r + beat * 31, 181);
      const uint32_t rgb = Mix(kLights[int(on * 4.99f)], 0x1C0638, on > 0.45f ? 0.0f : 0.72f);
      s.Shape({{float(i) * k0 + 0.4f, y0 + 0.4f}, {float(i + 1) * k0 - 0.4f, y0 + 0.4f}, {float(i + 1) * k1 - 0.4f, y1 - 0.3f}, {float(i) * k1 + 0.4f, y1 - 0.3f}}, rgb, 0.95f);
    }
  }
  for (int i = 0; i < 34; ++i) {  // spots sliding round the walls
    const float an = t * 0.5f + float(i) * 0.61f;
    s.Oval(170 * std::sin(an), -34 + 48 * Hash(i, 182), 2.8f * std::fabs(std::cos(an)) + 1, 2, kLights[i % 5], 0.75f, 10);
  }
  // The ball: rows of mirrors, each catching the light as it turns.
  const float R = 24, by = -8;
  s.Line(0, -40, 0, by - R, 0xC8C8D8, 1, 1.2f);
  s.Bloom(0, by, 50, 44, 0xFFFFFF, 0.35f);
  s.Dot(0, by, R, 0x2A2A44, 1, 36);
  constexpr int kRows = 10;
  for (int r = 0; r < kRows; ++r) {
    const float a0 = -1.5708f + 3.1416f * float(r) / kRows, a1 = -1.5708f + 3.1416f * float(r + 1) / kRows, am = (a0 + a1) / 2;
    const int n = std::max(int(std::cos(am) * 22), 5);
    for (int i = 0; i < n; ++i) {
      const float l0 = std::fmod(6.2832f * float(i) / float(n) + t * 0.6f, 6.2832f) - 1.5708f, l1 = l0 + 6.2832f / float(n) * 0.9f;
      if (l0 < -1.5708f || l1 > 1.5708f) continue;  // the far side
      const float glint = 0.5f + 0.5f * std::sin((l0 * 3 + am * 5) + t * 2.6f + 6 * Hash(i + r * 31, 183));
      const float lit = std::clamp(0.35f + 0.5f * std::cos(l0 + 0.5f) - 0.3f * am, 0.0f, 1.0f);
      const uint32_t rgb = glint > 0.9f ? 0xFFFFFF : Mix(Mix(0x4A4A78, 0xE8ECFF, lit), kLights[(i + r * 3) % 5], 0.25f + 0.3f * glint);
      s.d->AddQuadFilled(s.P(std::sin(l0) * std::cos(a0) * R, by + std::sin(a0 + 0.03f) * R), s.P(std::sin(l1) * std::cos(a0) * R, by + std::sin(a0 + 0.03f) * R),
                         s.P(std::sin(l1) * std::cos(a1) * R, by + std::sin(a1) * R), s.P(std::sin(l0) * std::cos(a1) * R, by + std::sin(a1) * R), s.C(rgb));
    }
  }
  for (int i = 0; i < 5; ++i) {
    const float f = std::fmod(t * 0.8f + Hash(i, 184), 1.0f);
    s.Twinkle((Hash(i, 185) - 0.5f) * 38, by + (Hash(i, 186) - 0.5f) * 36, 8 * std::sin(f * 3.1416f), 0xFFFFFF);
  }
  s.Finish(0x1C0638, 0.55f, 0xFF7AD8);
}

// Kaiju Attack: downtown's worst night, in silhouette.
void KaijuAttack(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, breath = std::clamp(1.6f * std::sin(t * 1.4f) - 0.2f, 0.0f, 1.0f);
  s.Sky(0x2A0A2E, 0xC8283A, 0xFFB03A, 0.72f);
  s.Dot(-6, -2, 32, 0xFFD87A, 0.95f, 44);
  for (int i = 0; i < 5; ++i) s.Cloud(s.Across(float(i) / 4) + 5 * std::sin(t * 0.3f + float(i)), -27 + 10 * Hash(i, 191), 1.2f + Hash(i, 192), 0x6A143A, 0.55f);
  const auto skyline = [&](int n, float low, float tall, uint32_t rgb, int salt) {
    for (int i = 0; i < n; ++i) {
      const float w = (s.Right() - s.Left()) / float(n), x = s.Left() + w * float(i), h = low + tall * Hash(i, salt);
      s.Box(x, 38 - h, x + w * 0.94f, 38, rgb);
      if (Hash(i, salt + 1) > 0.7f) s.Box(x + w * 0.4f, 32 - h, x + w * 0.5f, 38 - h, rgb);
      for (int k = 0; k < 5; ++k)
        if (Hash(i * 5 + k, salt + 2) > 0.45f) s.Box(x + 2 + 4 * float(k % 2), 41 - h + 5 * float(k / 2), x + 4 + 4 * float(k % 2), 43.4f - h + 5 * float(k / 2), 0xFFD87A, 0.75f);
    }
  };
  skyline(30, 14, 18, 0x7A1A40, 193);
  // The monster: tail, back plates (lit as it charges), body, head with the jaw open, its breath.
  const float y = 1.2f * std::sin(t * 1.4f), sway = 3 * std::sin(t * 1.1f);
  const uint32_t ink = 0x1E0A22;
  s.Shape({{14, 20 + y}, {30, 26}, {46, 18}, {58, 0 + sway}, {61, -8 + sway}, {60, 6 + sway}, {52, 26}, {34, 38}, {10, 38}}, ink);
  for (int i = 0; i < 6; ++i) {
    const float f = float(i) / 5, px = 5 + 21 * f, py = -24 + 38 * f + y, k = 4 + 6 * std::sin(f * 3.1416f);
    s.Tri({px - 3, py + 3}, {px + 4, py + 7}, {px + k + 3, py - k}, Mix(ink, 0x6FF0FF, 0.25f + 0.75f * breath));
  }
  s.Shape({{-10, -24 + y}, {-3, -31 + y}, {6, -27 + y}, {12, -12 + y}, {22, 4 + y}, {27, 20 + y}, {24, 38}, {-17, 38}, {-16, 18 + y}, {-8, 2 + y}, {-6, -12 + y}}, ink);
  s.Shape({{-6, -31 + y}, {-15, -31.5f + y}, {-26, -26 + y}, {-27, -22.6f + y}, {-14, -22 + y}, {-2, -18 + y}, {4, -26 + y}}, ink);
  s.Shape({{-12, -20 + y}, {-24, -16 + y + 2 * breath}, {-23, -13.6f + y + 2 * breath}, {-8, -13 + y}, {-2, -19 + y}}, ink);
  s.Shape({{-7, -7 + y}, {-20, -4 + y}, {-25, -9 + y}, {-26, -3 + y}, {-20, 0.6f + y}, {-7, -1 + y}}, ink);
  s.Tri({-15, -27.6f + y}, {-9.6f, -26 + y}, {-14, -25 + y}, 0xFFF04A);
  if (breath > 0.02f) {
    const ImVec2 m = s.P(-20, -19 + y);
    for (const auto& [w, rgb, a] : {std::tuple{8.0f, 0x3AA8FFu, 0.45f}, std::tuple{4.4f, 0x8AF4FFu, 0.8f}, std::tuple{1.8f, 0xFFFFFFu, 1.0f}})
      GradientQuad(s.d, ImVec2(m.x, m.y - w * 0.3f * s.u), ImVec2(m.x, m.y + w * 0.3f * s.u), s.P(-20 - 92, 14 + w * breath), s.P(-20 - 92, 14 - w * breath), s.C(rgb, a * breath), s.C(rgb, a * breath),
                   s.C(rgb, a * breath * 0.7f), s.C(rgb, a * breath * 0.7f));
    s.Bloom(-20, -19 + y, 16, 13, 0x8AF4FF, 0.8f * breath);
  }
  // Helicopters, their searchlights crossing.
  for (int i = 0; i < 2; ++i) {
    const float hx = (i ? 52 : 82) + 6 * std::sin(t * 0.8f + float(i) * 2), hy = (i ? -26 : -12) + 2 * std::sin(t * 1.9f + float(i));
    GradientTriangle(s.d, s.P(hx - 5, hy + 2), s.P(-4, -22 + 12 * float(i)), s.P(2, 8 + 14 * float(i)), s.C(0xFFFFE0, 0.65f), s.C(0xFFFFE0, 0.05f));
    s.Oval(hx, hy, 6, 3, ink, 1, 14), s.Line(hx + 4, hy - 0.6f, hx + 13, hy - 1.6f, ink, 1, 1.4f), s.Tri({hx + 12, hy - 1}, {hx + 15, hy - 5}, {hx + 14, hy}, ink);
    const float rotor = 9 * std::fabs(std::sin(t * 21));
    s.Line(hx - rotor, hy - 4.4f, hx + rotor, hy - 4.4f, ink, 1, 0.9f), s.Line(hx, hy - 4.4f, hx, hy - 2, ink, 1, 0.9f);
  }
  skyline(24, 5, 15, 0x3A0E30, 197);
  for (int i = 0; i < 4; ++i) {
    const float x = -72 + 46 * float(i) + 6 * Hash(i, 199);
    s.Bloom(x, 32, 16, 14, 0xFF8A2E, 0.55f), Flame(s, x, 38, 11 + 5 * Hash(i, 200), float(i) * 2);
  }
  s.Finish(0x2A0A2E, 0.58f, 0xFFB03A);
}

// Pixel Quest: an ice level at dusk. The hero in the winged helmet skates for the gold pucks and jumps the cones.
void PixelQuest(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, px = 2;
  s.Sky(0x2A1A6A, 0xE86A9A, 0xFFC08A, 0.7f);
  s.Stars(24, -12);
  const auto snap = [&](float v) { return std::floor(v / px) * px; };
  for (int i = 0; i < 7; ++i) {  // clouds and peaks, in steps
    const float x = snap(s.Across(std::fmod(Hash(i, 211) + 4 - t * 0.012f, 1.0f))), y = -32 + px * std::floor(9 * Hash(i, 212));
    s.Box(x, y, x + 20, y + 6, 0xFFB8D0, 0.8f), s.Box(x + 4, y - 4, x + 14, y, 0xFFB8D0, 0.8f), s.Box(x, y + 4, x + 20, y + 6, 0xD87AB0, 0.8f);
  }
  for (int i = 0; i < 6; ++i) {
    const float x = snap(s.Across((float(i) + 0.5f) / 6));
    for (int k = 0; k < 7; ++k) s.Box(x - 18 + 2.4f * float(k), 21 - 3 * float(k + 1), x + 18 - 2.4f * float(k), 21 - 3 * float(k), k > 4 ? 0xFFFFFF : i % 2 ? 0x5A4AA8 : 0x6E5CC0);
  }
  // The ground scrolls by: snow, blocks of ice, a cone, floating ice with gold pucks over it.
  const float run = t * 26;
  s.Box(s.Left(), 21, s.Right(), 25, 0xFFFFFF), s.Box(s.Left(), 25, s.Right(), 27, 0xB8D8F8), s.Box(s.Left(), 27, s.Right(), 38, 0x5AA8E8);
  for (float x = s.Left() - std::fmod(run, 12.0f); x < s.Right(); x += 12) s.Box(x, 27, x + 1.4f, 32, 0x2E6AB8), s.Box(x + 6, 33, x + 7.4f, 38, 0x2E6AB8);
  s.Box(s.Left(), 32, s.Right(), 33, 0x2E6AB8);
  const float lap = 200, x0 = -100;
  const auto passing = [&](float at) { return x0 + std::fmod(at - run + 40 * lap, lap); };
  const float spin = std::fabs(std::cos(t * 5));
  for (int i = 0; i < 3; ++i) {
    const float x = passing(30 + 66 * float(i));
    for (int k = 0; k < 3; ++k) {
      const float bx = x + 11 * float(k);
      s.Box(bx, -8, bx + 10, 2, k == 1 ? 0xBFF0FF : 0x7AC8F8), s.Frame(bx, -8, bx + 10, 2, 0x1E4A9A, 1, 1), s.Box(bx + 2, -6, bx + 4, -4, 0xFFFFFF), s.Box(bx + 4, -4, bx + 6, -2, 0xFFFFFF, 0.6f);
      const float cy = -19 + 1.4f * std::sin(t * 4 + float(k));
      s.Oval(bx + 5, cy + 1.6f, 1 + 3.8f * spin, 2.6f, 0xB86A1E, 1, 16), s.Oval(bx + 5, cy, 1 + 3.8f * spin, 2.6f, 0xFFE24A, 1, 16), s.Oval(bx + 5, cy, 2.4f * spin, 1.4f, 0xFFF8C0, 1, 12);
    }
  }
  const float cone = passing(0);
  for (int k = 0; k < 6; ++k) s.Box(cone + 7 - 1.1f * float(k), 3 + 2.6f * float(k), cone + 11 + 1.1f * float(k), 5.7f + 2.6f * float(k), k == 2 || k == 3 ? 0xFFFFFF : 0xFF7A1E);
  s.Box(cone, 18.6f, cone + 18, 21, 0xD85A10);
  // The hero: jumps when a cone comes.
  const float near_cone = cone + 9, j = std::clamp(1 - std::fabs(near_cone) / 24, 0.0f, 1.0f), hop = 27 * (1 - (1 - j) * (1 - j));
  static constexpr const char* kRun0[] = {"W..TTTTTT...", "WWTTTTTTTT..", ".WWTTTTTTT..", "...TKKKKKT..", "...TSKSKS...", "....SSSS....", "..OOOOOOO...", ".OOOWWOOOO..", ".OOOOOOO.SS.", "..WWWWWW....", "..DDDDDD....", ".DD...DDD...", ".LLL...LLL.."};
  static constexpr const char* kRun1[] = {"W..TTTTTT...", "WWTTTTTTTT..", ".WWTTTTTTT..", "...TKKKKKT..", "...TSKSKS...", "....SSSS....", "..OOOOOOO...", "..OOWWOOO...", "..OOOOOOSS..", "..WWWWWW....", "...DDDDD....", "...DDDD.....", "...LLLLL...."};
  const auto colour = [](char ch) -> uint32_t {
    switch (ch) {
      case 'T': return 0x18B8B0;
      case 'W': return 0xFFFFFF;
      case 'O': return 0xFF8A1E;
      case 'S': return 0xFFC89A;
      case 'D': return 0x1E2A5A;
      case 'L': return 0xD8E8F4;
      default: return 0x1A1420;
    }
  };
  const float hy = 21 - 13 * 3 - hop;
  if (hop > 2 || int(t * 8) % 2) Sprite(s, kRun0, -18, hy, 3, colour);
  else Sprite(s, kRun1, -18, hy, 3, colour);
  s.Line(15, hy + 20, 22, hy + 37, 0xE8B05A, 1, 2.2f), s.Box(20.6f, hy + 35.6f, 30, hy + 38.6f, 0x1A1420);
  s.Finish(0x2A1A6A, 0.66f, 0xFFFFFF);
}

// Pinball: bumpers flashing, the ball never quite where the flippers are.
void Pinball(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x0E1A5A, 0x3A0E6A);
  for (int i = 0; i < 9; ++i) s.Ring(0, 40, 26 + 17 * float(i), 26 + 17 * float(i), 3.1416f, 6.2832f, i % 2 ? 0xFF3A9A : 0x2AD8FF, 0.30f, 2.4f, 28);
  s.Stars(18, 37, 0xFFE24A);
  // The ball's path between the bumpers; the one it just hit lights.
  constexpr ImVec2 kPath[] = {{-14, -9}, {17, -19}, {30, 9}, {2, 11}, {-34, -21}, {-25, 13}, {8, 24}};
  constexpr int kN = 7;
  const float p = std::fmod(t * 2.6f, float(kN));
  const int from = int(p), to = (from + 1) % kN;
  const float f = p - float(from), hit = std::pow(1 - f, 2.0f);
  const auto ball = [&](float g) { return ImVec2(kPath[from].x + (kPath[to].x - kPath[from].x) * g, kPath[from].y + (kPath[to].y - kPath[from].y) * g - 10 * g * (1 - g)); };
  constexpr struct { float x, y, r; uint32_t rgb; int hit; const char* text; } kBumpers[] = {
      {-20, -3, 11, 0xFF3A5A, 0, "100"}, {23, -23, 9, 0x2AD8FF, 1, "50"}, {39, 6, 10, 0xFFC83A, 2, "500"}, {-43, -24, 8, 0x6AF05A, 4, "50"}, {-68, 4, 9, 0xFF8A2E, -1, "250"}, {70, -14, 10, 0xB46AFF, -1, "100"}};
  for (const auto& b : kBumpers) {
    const float on = b.hit == from ? hit : 0.0f, r = b.r * (1 + 0.12f * on);
    s.Bloom(b.x, b.y, r * (1.7f + on), r * (1.7f + on), b.rgb, 0.35f + 0.6f * on);
    s.Dot(b.x + 1, b.y + 2, r, 0x05081E, 0.5f, 26), s.Dot(b.x, b.y, r, 0xF4F6FF, 1, 28), s.Dot(b.x, b.y, r * 0.82f, Mix(b.rgb, 0xFFFFFF, 0.6f * on), 1, 26);
    for (int k = 0; k < 8; ++k) s.Dot(b.x + std::cos(0.785f * float(k) + t) * r * 0.66f, b.y + std::sin(0.785f * float(k) + t) * r * 0.66f, r * 0.08f, 0xFFFFFF, 0.9f, 6);
    s.Dot(b.x, b.y, r * 0.5f, 0x141A4A, 1, 20), s.Text(b.text, b.x, b.y, r * 0.62f, 0xFFFFFF);
  }
  for (const float side : {-1.0f, 1.0f}) {  // slingshots, flippers, lane lights
    s.Shape({{side * 52, 16}, {side * 56, 33}, {side * 37, 38}}, 0xFF3A9A, 0.85f), s.Shape({{side * 51.6f, 20}, {side * 53.6f, 31}, {side * 42, 35}}, 0x2A0E5A);
    const float kick = std::clamp(3 * std::sin(t * 2.6f * 6.2832f / kN * 2 + (side > 0 ? 0.0f : 1.6f)) - 1.6f, 0.0f, 1.0f), an = 0.42f - 0.95f * kick;
    const float bx = side * 27, by = 26, ex = bx - side * 21 * std::cos(an), ey = by + 21 * std::sin(an);
    s.Shape({{bx, by - 3.6f}, {ex, ey - 1.6f}, {ex, ey + 1.8f}, {bx, by + 3.6f}}, 0xFFFFFF), s.Dot(bx, by, 3.6f, 0xFFFFFF, 1, 14), s.Dot(ex, ey, 1.8f, 0xFFFFFF, 1, 10), s.Dot(bx, by, 1.7f, 0xFF3A5A, 1, 10);
  }
  for (int i = 0; i < 9; ++i) s.Tilted(-32 + 8 * float(i), -34 + 0.05f * std::pow(float(i) - 4, 2.0f), 2.6f, 1.7f, 0, (i + int(t * 7)) % 3 ? 0x5A4A1E : 0xFFE24A, 1, 10);
  for (int i = 5; i >= 1; --i) {
    const ImVec2 q = ball(std::max(f - 0.05f * float(i), 0.0f));
    s.Dot(q.x, q.y, 4.4f - 0.5f * float(i), 0xBFE4FF, 0.32f, 12);
  }
  const ImVec2 q = ball(f);
  s.Dot(q.x, q.y, 4.8f, 0x8A94A8, 1, 20), s.Dot(q.x - 0.7f, q.y - 0.8f, 3.9f, 0xD8E0EE, 1, 18), s.Dot(q.x - 1.6f, q.y - 1.8f, 1.4f, 0xFFFFFF, 1, 10);
  s.Finish(0x0E1A5A, 0.55f, 0xFF3A9A);
}

namespace {
// A plush toy's head and ears (0 bear, 1 bunny, 2 frog, 3 chick).
void Plush(const Scene& s, float x, float y, float r, int kind) {
  constexpr uint32_t kFur[] = {0xB87A4A, 0xF4C8DC, 0x6AC85A, 0xFFD84A};
  const uint32_t fur = kFur[kind], in = Mix(fur, 0xFFFFFF, 0.5f);
  for (const float side : {-1.0f, 1.0f}) {
    if (kind == 0) s.Dot(x + side * r * 0.72f, y - r * 0.72f, r * 0.38f, fur, 1, 12), s.Dot(x + side * r * 0.72f, y - r * 0.72f, r * 0.2f, in, 1, 8);
    if (kind == 1) s.Tilted(x + side * r * 0.42f, y - r * 1.35f, r * 0.24f, r * 0.7f, side * 0.18f, fur, 1, 12), s.Tilted(x + side * r * 0.42f, y - r * 1.35f, r * 0.12f, r * 0.5f, side * 0.18f, 0xFF9AB8, 1, 10);
    if (kind == 2) s.Dot(x + side * r * 0.5f, y - r * 0.8f, r * 0.36f, fur, 1, 12);
  }
  s.Dot(x, y, r, fur, 1, 20), s.Oval(x, y + r * 0.34f, r * 0.52f, r * 0.4f, in, 1, 14);
  for (const float side : {-1.0f, 1.0f})
    if (kind == 2) s.Dot(x + side * r * 0.5f, y - r * 0.82f, r * 0.18f, 0x14141C, 1, 8);
    else s.Dot(x + side * r * 0.36f, y - r * 0.12f, r * 0.13f, 0x14141C, 1, 8);
  if (kind == 3) s.Tri({x - r * 0.24f, y + r * 0.1f}, {x + r * 0.24f, y + r * 0.1f}, {x, y + r * 0.46f}, 0xFF8A2E);
  else s.Oval(x, y + r * 0.16f, r * 0.14f, r * 0.10f, 0x3A1E24, 1, 8);
}
}  // namespace

// Claw Machine: it's rigged, but this time it has the bear.
void ClawMachine(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0xFF5AA0, 0xFFA85A);
  for (int i = 0; i < 30; ++i) s.Dot(s.Across(Hash(i, 221)), -36 + 72 * Hash(i, 222), 1.4f + 2 * Hash(i, 223), 0xFFFFFF, 0.28f, 10);
  // The cabinet: a window onto the plush pile, bulbs running round it.
  const float x0 = -58, x1 = 58, y0 = -31, y1 = 38;
  s.Box(x0 - 7, y0 - 8, x1 + 7, y1 + 6, 0xD81E4A, 1, 5), s.Box(x0, y0, x1, y1, 0x2A1450, 1, 2);
  s.d->AddRectFilledMultiColor(s.P(x0, y0), s.P(x1, y1), s.C(0x3A6AE8), s.C(0x8A4AE8), s.C(0xE84AB0), s.C(0x4AC8E8));
  for (int i = 0; i < 26; ++i) {
    const float f = float(i) / 26 * 2 * (124 + 60);
    const ImVec2 p = f < 124 ? ImVec2(-62 + f, -35) : f < 184 ? ImVec2(62, -35 + f - 124) : f < 308 ? ImVec2(62 - (f - 184), -35) : ImVec2(-62, -35 + f - 308);
    s.Dot(p.x, p.y, 1.7f, (i + int(t * 6)) % 3 ? 0xFFF0A8 : 0xFFFFFF, (i + int(t * 6)) % 3 ? 0.65f : 1, 8);
  }
  // One six-second go: across, down, grab, up with the bear.
  const float g = std::fmod(t + 2.2f, 6.0f), down = g < 1.5f ? 0 : g < 2.7f ? (g - 1.5f) / 1.2f : g < 3.2f ? 1 : g < 4.6f ? 1 - (g - 3.2f) / 1.4f : 0;
  const float ease = down * down * (3 - 2 * down), cx = g < 1.5f ? 26 * (1 - g / 1.5f) * (1 - g / 1.5f) : g > 4.8f ? 26 * std::pow((g - 4.8f) / 1.2f, 2.0f) : 0, cy = -18 + 23 * ease;
  const bool held = g > 2.9f;
  for (int row = 0; row < 3; ++row)
    for (int i = 0; i < 8; ++i) {
      const float x = -53 + 15 * float(i) + (row % 2 ? 7.5f : 0.0f), r = 7 + 1.4f * Hash(i * 3 + row, 224);
      if (x < x1 - 4) Plush(s, x, 15 + 10 * float(row) - (std::fabs(x) < 10 ? -2.0f : 2 * Hash(i + row * 8, 225)), r, int(3.99f * Hash(i * 3 + row, 226)));
    }
  const float by = held ? cy + 15 : 20;
  if (held && g < 5.7f) {
    s.Oval(cx, by + 11, 7, 7.4f, 0xB87A4A, 1, 18), s.Oval(cx, by + 12, 4, 4.8f, 0xE0B48A, 1, 14);
    Plush(s, cx + 0.6f * std::sin(t * 9), by, 9, 0);
  }
  s.Box(x0, -31, x1, -28, 0xC8D0DE), s.Box(cx - 7, -31, cx + 7, -26, 0x5A6478, 1, 1);
  s.Line(cx, -26, cx, cy, 0xE8EEF6, 1, 1.3f), s.Box(cx - 5, cy - 3, cx + 5, cy + 3, 0x8A94A8, 1, 1.4f), s.Box(cx - 4, cy - 2, cx - 1.4f, cy + 2, 0xE8EEF6);
  const float grip = held ? 0.0f : 1.0f;
  for (const float side : {-1.0f, 0.0f, 1.0f}) {
    const float o = side * (10 + 4 * grip);
    s.Curve({cx + side * 3, cy + 3}, {cx + o * 1.2f, cy + 6}, {cx + o * 1.2f, cy + 12}, {cx + side * (6 + 4 * grip), cy + 18}, 0xD8E0EC, 1, 1.9f, 9);
  }
  // The glass.
  s.Shape({{x0 + 6, y1}, {x0 + 18, y1}, {x0 + 46, y0}, {x0 + 34, y0}}, 0xFFFFFF, 0.13f), s.Shape({{x0 + 24, y1}, {x0 + 28, y1}, {x0 + 56, y0}, {x0 + 52, y0}}, 0xFFFFFF, 0.13f);
  s.Finish(0x7A1450, 0.62f, 0xFFE9A8);
}

// Bubble Hockey: the dome game from every rink lobby, rods spinning.
void BubbleHockey(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0xF4FAFF, 0xC8DEEE);
  s.Box(-2.4f, -37, 2.4f, 37, 0xD0102A, 0.9f), s.Circle(0, 0, 21, 0x1B4FA8, 0.9f, 1.6f, 40), s.Dot(0, 0, 2.4f, 0x1B4FA8, 1, 12);
  for (const float side : {-1.0f, 1.0f}) {
    s.Box(side * 62 - 2, -37, side * 62 + 2, 37, 0x1B4FA8, 0.9f), s.Circle(side * 98, 18, 14, 0xD0102A, 0.7f, 1.2f, 28), s.Circle(side * 98, -18, 14, 0xD0102A, 0.7f, 1.2f, 28);
  }
  for (const float y : {-22.0f, 0.0f, 22.0f}) s.Line(s.Left(), y + 3, s.Right(), y + 3, 0x24405A, 0.28f, 2.4f);  // slots
  // A player on his rod: the base, the body turning about it, the stick sweeping round.
  const auto man = [&](float x, float y, float an, uint32_t shirt) {
    s.Oval(x + 2, y + 5, 8, 2.6f, 0x24405A, 0.35f, 16);
    const float face = std::cos(an), reach = std::sin(an);
    s.Line(x + 3 * reach, y - 5, x + 15 * reach, y + 4 + 1.5f * face, 0xC98A4B, 1, 1.5f), s.Line(x + 15 * reach, y + 4 + 1.5f * face, x + 19 * reach, y + 4 + 2.5f * face, 0x1A1A22, 1, 2);
    s.Box(x - 3.4f * std::fabs(face) - 1.6f, y - 1, x + 3.4f * std::fabs(face) + 1.6f, y + 5, 0x1E2438, 1, 1);
    s.Box(x - 4.4f * std::fabs(face) - 2.4f, y - 11, x + 4.4f * std::fabs(face) + 2.4f, y, shirt, 1, 2), s.Box(x - 4.4f * std::fabs(face) - 2.4f, y - 5, x + 4.4f * std::fabs(face) + 2.4f, y - 3, 0xFFFFFF);
    s.Dot(x, y - 14, 3.8f, 0xF4C8A0, 1, 14), s.d->PathArcTo(s.P(x, y - 14.6f), 4.2f * s.u, 3.1416f, 6.2832f, 10), s.d->PathFillConvex(s.C(shirt));
  };
  // The puck, passed round; each man spins as it comes by him.
  constexpr struct { float x, y; uint32_t rgb; } kMen[] = {{-38, -10, 0xD8232F}, {8, -13, 0x1B4FD8}, {41, 9, 0xD8232F}, {-11, 13, 0xD8232F}, {-47, 27, 0x1B4FD8}, {30, 31, 0x1B4FD8}};
  constexpr int kOrder[] = {0, 1, 2, 5, 3, 4};
  const float p = std::fmod(t * 1.5f, 6.0f);
  const int i0 = int(p);
  const float f = p - float(i0), e = 1 - (1 - f) * (1 - f);
  const auto &a = kMen[kOrder[i0]], &b = kMen[kOrder[(i0 + 1) % 6]];
  const float ax = a.x + 15, ay = a.y + 6, bx = b.x + 15, by = b.y + 6, qx = ax + (bx - ax) * e, qy = ay + (by - ay) * e;
  for (int i = 1; i < 6; ++i) s.Dot(qx - (bx - ax) * 0.05f * float(i) * (1 - f), qy - (by - ay) * 0.05f * float(i) * (1 - f), 2.6f - 0.3f * float(i), 0x5A7A9A, 0.25f, 10);
  for (int k = 0; k < 6; ++k) {
    const bool his = kOrder[i0] == k;
    man(kMen[k].x, kMen[k].y, 1.5708f + (his ? 6.2832f * std::min(f * 2, 1.0f) : 0.2f * std::sin(t * 5 + float(k))), kMen[k].rgb);
  }
  s.Oval(qx, qy + 1.4f, 4, 1.9f, 0x0A0A10, 1, 16), s.Oval(qx, qy, 4, 1.9f, 0x34343E, 1, 16);
  // The dome.
  s.Ring(0, 40, 150, 78, 3.35f, 4.3f, 0xFFFFFF, 0.9f, 3, 24), s.Ring(0, 40, 142, 71, 4.6f, 5.1f, 0xFFFFFF, 0.6f, 1.8f, 14);
  s.Finish(0x173A5E, 0.76f, 0xD0102A, 0.8f);
}

// Lava Lamp: three of them on a wall that was never tasteful.
void LavaLamp(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x4A1A5A, 0x7A2A4A);
  constexpr uint32_t kBands[] = {0xF0562E, 0xF89A2E, 0xFFD25A, 0xC83A5A};
  for (int i = 0; i < 4; ++i) s.Wave(-26 + 15 * float(i), 7, 130, 6, kBands[i], kBands[i], 0.9f, -26 + 15 * float(i) + 14, 0.5f * float(i));
  s.Floor(31, 0x6A3E22, 0x3A1E10);
  const auto lamp = [&](float x, float k, uint32_t glass, uint32_t wax, float seed) {
    const float foot = 36, top = foot - 66 * k, neck = foot - 15 * k;
    s.Bloom(x, foot - 36 * k, 36 * k, 42 * k, wax, 0.6f);
    s.Shape({{x - 9 * k, neck}, {x + 9 * k, neck}, {x + 5.6f * k, foot - 8 * k}, {x + 11 * k, foot}, {x - 11 * k, foot}, {x - 5.6f * k, foot - 8 * k}}, 0xD8DEEA);
    s.Shape({{x - 9 * k, neck}, {x - 4 * k, neck}, {x - 2.6f * k, foot - 8 * k}, {x - 5 * k, foot}, {x - 11 * k, foot}, {x - 5.6f * k, foot - 8 * k}}, 0xFFFFFF, 0.8f);
    const auto half = [&](float y) { const float f = (y - top) / (neck - top); return (5.6f + 8.4f * std::sin(f * 2.3f + 0.05f)) * k; };  // the glass's half-width
    ImVec2 pts[24];
    for (int i = 0; i < 12; ++i) {
      const float y = top + (neck - top) * float(i) / 11;
      pts[i] = s.P(x + half(y), y), pts[23 - i] = s.P(x - half(y), y);
    }
    FillShape(s.d, pts, 24, s.C(glass));
    s.Oval(x, neck - 3 * k, half(neck - 3 * k) * 0.95f, 4.6f * k, wax, 1, 20), s.Oval(x, top + 3 * k, 4.6f * k, 2.4f * k, wax, 1, 14);
    for (int i = 0; i < 6; ++i) {  // the wax, rising and sinking, stretched as it goes
      const float ph = t * (0.32f + 0.16f * Hash(i, 231)) + seed + 6.28f * Hash(i, 232), f = 0.5f + 0.5f * std::sin(ph), stretch = 1 + 0.35f * std::fabs(std::cos(ph));
      const float y = neck - 6 * k - f * (neck - top - 14 * k), r = std::min((3 + 4.4f * Hash(i, 233)) * k, half(y) * 0.8f), bx = x + (half(y) - r) * 0.8f * std::sin(ph * 1.7f + float(i));
      s.Oval(bx, y, r / std::sqrt(stretch), r * stretch, wax, 1, 20), s.Oval(bx - r * 0.25f, y - r * 0.35f * stretch, r * 0.35f, r * 0.42f, Mix(wax, 0xFFFFFF, 0.55f), 0.85f, 10);
    }
    for (int i = 1; i < 8; ++i) {
      const float ya = top + (neck - top) * float(i) / 9, yb = top + (neck - top) * float(i + 1) / 9;
      s.Line(x - half(ya) * 0.78f, ya, x - half(yb) * 0.78f, yb, 0xFFFFFF, 0.5f, 1.5f * k);
    }
    s.Shape({{x - 5.8f * k, top + 0.8f}, {x + 5.8f * k, top + 0.8f}, {x + 3.4f * k, top - 6 * k}, {x - 3.4f * k, top - 6 * k}}, 0xD8DEEA);
  };
  lamp(-40, 0.72f, 0x1E4AA8, 0x4AF0C8, 2.0f), lamp(40, 0.72f, 0x5A1E8A, 0xFFD24A, 4.0f), lamp(0, 0.98f, 0x6A1048, 0xFF6A3A, 0.0f);
  s.Finish(0x3A1040, 0.62f, 0xFFD25A);
}

// Mixtape: side A, the spools going round, the equalizer keeping up.
void Mixtape(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x1A1238, 0x2E1A5A);
  for (int i = 0; i < 46; ++i) {  // the equalizer
    const float x = s.Left() + float(i) * 10.4f;
    if (x > s.Right()) break;
    const float h = 9 + 32 * std::fabs(std::sin(t * (2.2f + 1.5f * Hash(i, 241)) + 6 * Hash(i, 242))) * (0.5f + 0.5f * Hash(i, 243));
    for (int k = 0; k * 5 < int(h); ++k) s.Box(x, 33 - 5 * float(k), x + 8, 36.4f - 5 * float(k), k > 5 ? 0xFF3A6A : k > 3 ? 0xFFC83A : 0x2AD8C8, 0.72f);
  }
  const float tilt = 0.03f * std::sin(t * 1.4f), cs = std::cos(tilt), sn = std::sin(tilt);
  const auto at = [&](float x, float y) { return ImVec2(x * cs - y * sn, x * sn + y * cs); };
  const auto box = [&](float x0, float y0, float x1, float y1, uint32_t rgb, float a = 1) { s.Shape({at(x0, y0), at(x1, y0), at(x1, y1), at(x0, y1)}, rgb, a); };
  s.ShapeAt({{-44, -27}, {44, -27}, {47, -24}, {47, 27}, {44, 30}, {-44, 30}, {-47, 27}, {-47, -24}}, 2, 3, 1, tilt, 1, 0x07050F, 0.5f);
  s.ShapeAt({{-44, -30}, {44, -30}, {47, -27}, {47, 27}, {44, 30}, {-44, 30}, {-47, 27}, {-47, -27}}, 0, 0, 1, tilt, 1, 0xF2EDE0);
  s.ShapeAt({{-30, 30}, {-26, 18}, {26, 18}, {30, 30}}, 0, 0, 1, tilt, 1, 0xD6CEBB);
  box(-41, -26, 41, 15, 0xFF5A4A), box(-41, -26, 41, -14, 0xFFFDF4);
  constexpr uint32_t kStripes[] = {0xFF8A3A, 0xFFC83A, 0x2AC8B8, 0x2A6AD8};
  for (int i = 0; i < 4; ++i) box(-41, -1 + 4 * float(i), 41, 3 + 4 * float(i), kStripes[i]);
  box(-38, -17, 38, -16.3f, 0x8AA8D8);
  s.ShapeAt({{-24, -10}, {24, -10}, {27, -7}, {27, 7}, {24, 10}, {-24, 10}, {-27, 7}, {-27, -7}}, 0, 1, 1, tilt, 1, 0x1A1624);
  // Spools: the tape pack goes from one to the other.
  const float run = std::fmod(t / 12, 1.0f);
  for (const float side : {-1.0f, 1.0f}) {
    const ImVec2 h = at(side * 15, 1);
    s.Dot(h.x, h.y, 8.8f - (side < 0 ? 2.4f * run : 2.4f * (1 - run)), 0x5A3420, 1, 26), s.Dot(h.x, h.y, 5.6f, 0xF4F4F4, 1, 22), s.Dot(h.x, h.y, 3.9f, 0x1A1624, 1, 18);
    for (int k = 0; k < 6; ++k) {
      const float an = t * 2.4f + 1.0472f * float(k);
      s.Line(h.x + std::cos(an) * 2.2f, h.y + std::sin(an) * 2.2f, h.x + std::cos(an) * 4.6f, h.y + std::sin(an) * 4.6f, 0xF4F4F4, 1, 1.4f);
    }
  }
  box(-6, -5, 6, 7, 0x3A3248);
  for (int i = 0; i < 4; ++i) box(-4.6f + 2.6f * float(i), -3, -3.6f + 2.6f * float(i), 5, 0x8A80A0);
  const ImVec2 title = at(5, -20.6f), a0 = at(-36, -20);
  s.Text("GOAL SONGS VOL. 1", title.x, title.y, 6.6f, 0x2A3A6A), s.Text("A", a0.x, a0.y, 10, 0xFF5A4A);
  for (const float x : {-43.4f, 43.4f})
    for (const float y : {-26.4f, 26.4f}) {
      const ImVec2 q = at(x, y);
      s.Dot(q.x, q.y, 1.6f, 0x9A9484, 1, 10);
    }
  for (const float x : {-19.0f, -9.0f, 9.0f, 19.0f}) {
    const ImVec2 q = at(x, 25);
    s.Dot(q.x, q.y, 1.9f, 0x1A1624, 1, 10);
  }
  s.Finish(0x1A1238, 0.58f, 0xFF8A6A);
}

// Flying Toast: chrome toasters on little wings, off across the night as they did in 1989.
void FlyingToast(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x05060F, 0x0C1230);
  s.Stars(60, 37);
  const auto toaster = [&](float x, float y, float k, float beat) {
    const float flap = std::sin(beat);
    const auto wing = [&](float ox, float dim) {  // feathers fanned from the shoulder
      for (int i = 0; i < 5; ++i)
        s.ShapeAt({{0, 2.4f}, {-3, -3}, {9 + 2.4f * float(4 - i), -3.4f}, {15 + 3.4f * float(4 - i), 0}, {9 + 2.4f * float(4 - i), 2.6f}}, x + ox * k, y - 4 * k, k, -(0.95f * flap) + 0.24f * float(i) - 0.5f, 1,
                  Mix(0xFFFFFF, 0x8AA0D0, dim + 0.09f * float(i)));
    };
    wing(5, 0.4f);
    s.Shape({{x - 8 * k, y - 11 * k}, {x - 7 * k, y - 19 * k}, {x + 6 * k, y - 20 * k}, {x + 6 * k, y - 11 * k}}, 0x9A5A22), s.Shape({{x - 6.4f * k, y - 11 * k}, {x - 5.4f * k, y - 17.4f * k}, {x + 4.6f * k, y - 18.2f * k}, {x + 4.6f * k, y - 11 * k}}, 0xEDB66A);
    s.d->AddRectFilledMultiColor(s.P(x - 16 * k, y - 11 * k), s.P(x + 12 * k, y + 10 * k), s.C(0xF6FAFF), s.C(0xA8B6D0), s.C(0x5A6888), s.C(0xC8D4E8));
    s.Shape({{x + 12 * k, y - 11 * k}, {x + 19 * k, y - 14 * k}, {x + 19 * k, y + 6 * k}, {x + 12 * k, y + 10 * k}}, 0x4A5878), s.Shape({{x - 16 * k, y - 11 * k}, {x - 9 * k, y - 14 * k}, {x + 19 * k, y - 14 * k}, {x + 12 * k, y - 11 * k}}, 0xDCE6F6);
    s.Box(x - 9 * k, y - 13.2f * k, x + 12 * k, y - 12 * k, 0x1A2036), s.Box(x - 16 * k, y - 1 * k, x + 12 * k, y + 0.6f * k, 0x2A3450, 0.8f), s.Shape({{x - 14 * k, y - 9 * k}, {x - 9 * k, y - 9 * k}, {x - 12 * k, y - 3 * k}, {x - 14 * k, y - 3 * k}}, 0xFFFFFF, 0.95f);
    s.Box(x + 14.4f * k, y - 7 * k, x + 17 * k, y - 4 * k, 0x14141C), s.Box(x - 17 * k, y + 9 * k, x + 13 * k, y + 11 * k, 0x1A2036);
    wing(-1, 0.0f);
  };
  const auto toast = [&](float x, float y, float k) {
    s.Shape({{x - 9 * k, y - 4 * k}, {x - 5 * k, y - 9 * k}, {x + 6 * k, y - 8 * k}, {x + 10 * k, y - 3 * k}, {x + 8 * k, y + 8 * k}, {x - 7 * k, y + 7 * k}}, 0x9A5A22);
    s.Shape({{x - 7 * k, y - 3.6f * k}, {x - 4 * k, y - 7 * k}, {x + 5 * k, y - 6 * k}, {x + 8 * k, y - 2.4f * k}, {x + 6.2f * k, y + 6 * k}, {x - 5.4f * k, y + 5.2f * k}}, 0xF2C27A);
    s.Oval(x + 0.6f * k, y - 1 * k, 3.4f * k, 2.4f * k, 0xFFE9A0, 1, 12);
  };
  // All sliding down and to the left, wrapping round.
  for (int i = 0; i < 15; ++i) {
    const float k = 0.42f + 0.3f * Hash(i, 251), v = 14 + 12 * k, f = std::fmod(Hash(i, 252) * 200 + t * v, 200.0f);
    const float x = 118 - f * 1.05f, y = -58 + 62 * float(i % 3) - 12 + f * 0.36f;
    if (std::fabs(x) < 30 && std::fabs(y) < 30) continue;  // behind the big one
    if (i % 3 == 1) toast(x, y, k * 1.2f);
    else toaster(x, y, k, t * 9 + float(i) * 2);
  }
  toaster(-1, 6 + 2 * std::sin(t * 2), 1.45f, t * 8);
  s.Finish(0x05060F, 0.5f, 0x8AA8FF);
}

// Screensaver: will it hit the corner? (It does, now and then.)
void Screensaver(const Canvas& c) {
  const Scene s(c);
  const float t = s.t + 0.35f;
  s.Sky(0x04060E, 0x0A1020);
  // The room it bounces in: an old monitor round the stage.
  const float w = 58, h = 35;
  s.Box(-w - 5, -h - 4, w + 5, h + 4, 0xCFC6B2, 1, 4), s.Box(-w - 1.6f, -h - 1, w + 1.6f, h + 1, 0x8A8270, 1, 3), s.Box(-w, -h, w, h, 0x070B18, 1, 2.6f);
  s.Bloom(0, 0, 70, 44, 0x2A4A8A, 0.35f);
  const float bw = 21, bh = 11.6f, fx = t * 0.83f, fy = t * 1.245f, x = PingPong(fx + 1) * (w - bw - 1), y = PingPong(fy + 1) * (h - bh - 1);
  const int bounces = int(std::floor((fx + 1) / 2)) + int(std::floor((fy + 1) / 2));
  constexpr uint32_t kInks[] = {0xFF4A6A, 0x4AD8FF, 0xFFD23A, 0x7AF06A, 0xC87AFF, 0xFF8A3A};
  const uint32_t ink = kInks[bounces % 6];
  for (int i = 5; i >= 1; --i) {  // where it has been
    const float g = 0.09f * float(i), px = PingPong(fx + 1 - 0.83f * g) * (w - bw - 1), py = PingPong(fy + 1 - 1.245f * g) * (h - bh - 1);
    if (fx + 1 > g) s.Frame(px - bw, py - bh, px + bw, py + bh, ink, 0.20f - 0.03f * float(i), 1, 6);
  }
  s.Bloom(x, y, 32, 22, ink, 0.45f);
  s.Oval(x, y + 6.6f, 18, 4.6f, ink, 1, 30), s.Oval(x, y + 6.6f, 6, 1.3f, 0x070B18, 1, 16);  // the disc is a puck
  s.Text("RINKSIDE", x, y - 4.4f, 11.4f, ink);
  for (float ly = -h; ly < h; ly += 2.4f) s.Box(-w, ly, w, ly + 0.8f, 0x000000, 0.22f);
  s.Shape({{-w + 6, -h + 3}, {-w + 34, -h + 3}, {-w + 12, h - 8}, {-w + 3, h - 8}}, 0xFFFFFF, 0.05f);
  s.Dot(w - 2, h + 2.4f, 1, 0x4AF06A, std::fmod(t, 1.4f) < 0.9f ? 1.0f : 0.35f, 8);
  for (int i = 0; i < 26; ++i) {  // stars flying by, on the wall behind it
    const float f = std::fmod(Hash(i, 261) + t * 0.16f, 1.0f), an = 6.2832f * Hash(i, 262), r = 60 + 220 * f * f;
    const float sx = std::cos(an) * r, sy = std::sin(an) * r * 0.3f;
    if (std::fabs(sx) > w + 7) s.Line(sx, sy, sx * 1.03f, sy * 1.03f, 0xC8D8FF, f, 0.5f + f);
  }
  s.Finish(0x04060E, 0.5f, ink, 0.8f);
}

// Cherry Blossom: the mountain, the gate, and petals over both.
void CherryBlossom(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x7FA8E0, 0xF8C0D4, 0xFFE9D8, 0.65f);
  s.Dot(-12, -8, 17, 0xFF6A5A, 0.95f, 36);
  s.Shape({{-62, 20}, {-22, -14}, {-14, -19}, {-6, -19}, {4, -13}, {50, 20}}, 0x5E78B4), s.Shape({{-30, -7.6f}, {-22, -14}, {-14, -19}, {-6, -19}, {4, -13}, {12, -7.4f}, {6, -9}, {1, -4}, {-5, -9}, {-11, -3}, {-17, -9}, {-23, -5}}, 0xFFFFFF);
  for (int i = 0; i < 4; ++i) s.Oval(-70 + 50 * float(i) + 5 * std::sin(t * 0.3f + float(i)), 8 + 4 * Hash(i, 271), 34, 2.6f, 0xFFFFFF, 0.6f, 20);
  s.Wave(18, 2, 130, 0, 0xC88AB0, 0x8A5A94), s.Floor(25, 0x6FA8C8, 0x3E7AA8);
  for (int i = 0; i < 7; ++i) {
    const float x = s.Across(Hash(i, 272)) + 4 * std::sin(t + float(i)), y = 27 + 9 * Hash(i, 273);
    s.Line(x, y, x + 12 + 10 * Hash(i, 274), y, 0xFFE4EE, 0.7f, 0.8f);
  }
  // The gate, standing in the water.
  const uint32_t red = 0xD83028, dark = 0x9A1E20;
  s.Shape({{12, 35}, {14, -10}, {18, -10}, {17, 35}}, red), s.Shape({{42, 35}, {41, -10}, {37, -10}, {38, 35}}, red), s.Box(9, -4, 46, -0.6f, red), s.Box(26, -10, 29, -4, dark);
  s.Shape({{3, -17}, {27, -13.4f}, {52, -17}, {50.6f, -10.6f}, {27, -9}, {4.6f, -10.6f}}, red), s.Shape({{2, -20}, {27, -16}, {53, -20}, {52, -16.6f}, {27, -13}, {3, -16.6f}}, 0x2A1E2E);
  for (const float x : {14.6f, 40.0f}) s.Oval(x, 35, 7, 1.4f, 0xE8F6FF, 0.6f, 14);
  // Branches from the corner, blossoms on them.
  const float sway = 1.2f * std::sin(t * 0.9f);
  constexpr struct { float x, y, r; } kPuffs[] = {{-70, -30, 12}, {-55, -33, 11}, {-40, -30, 10}, {-26, -34, 8}, {-46, -21, 7}, {-62, -18, 9}, {-13, -35, 6}, {60, -34, 12}, {76, -30, 13}, {92, -33, 14}, {70, -20, 7}};
  s.Curve({-150, -12}, {-84, -16}, {-50, -34 + sway}, {-10, -34 + sway}, 0x4A2E34, 1, 3.4f, 14), s.Curve({-72, -23}, {-60, -20}, {-52, -20}, {-44, -19 + sway}, 0x4A2E34, 1, 2, 8), s.Curve({160, -14}, {104, -18}, {80, -30 + sway}, {54, -34 + sway}, 0x4A2E34, 1, 3.4f, 10);
  for (int n = 0; n < 11; ++n) {
    const auto& p = kPuffs[n];
    for (int i = 0; i < 7; ++i) {
      const float an = 6.2832f * Hash(i + n * 7, 275), r = p.r * 0.72f * std::sqrt(Hash(i + n * 7, 276));
      s.Dot(p.x + std::cos(an) * r * 1.3f, p.y + std::sin(an) * r + sway * 0.8f, p.r * (0.3f + 0.18f * Hash(i + n * 7, 277)), i % 3 == 0 ? 0xFFE3EC : i % 3 == 1 ? 0xFFA8C6 : 0xF57FA8, 1, 12);
    }
  }
  for (int i = 0; i < 34; ++i) {
    const ImVec2 p = s.Falling(i, 11, 9, 480);
    s.Tilted(p.x, p.y, 1.8f, 0.9f + 0.6f * std::sin(t * 3 + float(i)), t * 1.4f + float(i), i % 2 ? 0xFFB3CE : 0xFFE3EC, 0.95f, 8);
  }
  s.Finish(0x5A3A74, 0.62f, 0xFFD0DE);
}

// Campfire: a tent, a kettle of stars, one marshmallow going well.
void Campfire(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, glow = 0.85f + 0.15f * std::sin(t * 9) * std::sin(t * 5.3f);
  s.Sky(0x060B24, 0x14285A, 0x2A4A70, 0.6f);
  s.Stars(54, 12);
  for (int i = 0; i < 22; ++i) s.Bloom(-120 + 12 * float(i), -30 + 1.6f * float(i) + 3 * std::sin(float(i)), 14, 7, 0x8AA8FF, 0.13f);  // the milky way
  s.Shape({{-150, 20}, {-104, -8}, {-70, 6}, {-34, -14}, {8, 8}, {50, -12}, {96, 6}, {130, -8}, {190, 20}}, 0x0E1C3E);
  for (int i = 0; i < 18; ++i) {  // pines
    const float x = s.Across((float(i) + 0.5f * Hash(i, 281)) / 17), h = 26 + 18 * Hash(i, 282), base = 24;
    if (std::fabs(x) < 15) continue;
    for (int k = 0; k < 4; ++k) {
      const float top = base - h + float(k) * h * 0.21f, w = h * (0.11f + 0.06f * float(k));
      s.Tri({x, top}, {x + w, top + h * 0.34f}, {x - w, top + h * 0.34f}, i % 2 ? 0x0A2430 : 0x0E2E38);
    }
  }
  s.Wave(22, 1.4f, 90, 0, 0x1E3A2E, 0x0A1A1C);
  s.Bloom(0, 24, 78, 34, 0xFF9A3A, 0.55f * glow);
  // The tent, lit from inside.
  s.Shape({{26, 30}, {46, -6}, {76, 30}}, 0xE8763A), s.Shape({{46, -6}, {76, 30}, {94, 25}, {60, -6}}, 0xA84A22), s.Shape({{40, 30}, {46.6f, -2}, {56, 30}}, 0xFFD98A, glow), s.Shape({{46.6f, -2}, {49, 30}, {56, 30}}, 0xC85A2A);
  s.Line(46, -6, 45, -10, 0xE8D8B8, 1, 1.2f), s.Line(60, -6, 60, -10, 0xE8D8B8, 1, 1.2f);
  // A log seat, stones, logs, fire, sparks.
  s.Box(-66, 23, -34, 31, 0x6A4228, 1, 3.6f), s.Oval(-35, 27, 2.6f, 4, 0xD8A86A, 1, 14), s.Oval(-35, 27, 1.3f, 2, 0x9A6A3A, 1, 10);
  for (int i = 0; i < 11; ++i) {
    const float an = 3.1416f * float(i) / 10;
    s.Oval(std::cos(an) * 20, 31 + std::sin(an) * 4, 3.6f, 2.8f, i % 2 ? 0x7A808C : 0x5E6470, 1, 12);
  }
  s.ShapeAt({{-15, -2.4f}, {15, -2.4f}, {15, 2.4f}, {-15, 2.4f}}, 0, 29, 1, 0.3f, 1, 0x5A3420), s.ShapeAt({{-15, -2.4f}, {15, -2.4f}, {15, 2.4f}, {-15, 2.4f}}, 0, 29, 1, -0.3f, 1, 0x7A4A2C);
  Flame(s, -7, 30, 28, 1.3f), Flame(s, 7, 30, 30, 4), Flame(s, 0, 31, 47, 0);
  for (int i = 0; i < 18; ++i) {
    const float f = std::fmod(t * (0.4f + 0.3f * Hash(i, 283)) + Hash(i, 284), 1.0f);
    s.Dot((Hash(i, 285) - 0.5f) * 18 + 9 * f * std::sin(t * 2 + float(i)), 8 - 50 * f, 0.9f * (1 - f) + 0.2f, i % 2 ? 0xFFD24A : 0xFF8A3A, 1 - f, 6);
  }
  const float dip = 1.2f * std::sin(t * 1.5f);
  s.Line(-52, 20, -17, -2 + dip, 0xA8764A, 1, 1.2f), s.Tilted(-16, -3 + dip, 4.8f, 3.4f, -0.56f, 0xFFF6E8, 1, 16), s.Tilted(-14.6f, -1.6f + dip, 3.4f, 1.7f, -0.56f, 0xD8924A, 0.75f, 12);
  s.Finish(0x060B24, 0.5f, 0xFFB03A);
}

// Thunderstorm: a lighthouse holding its corner of a very bad night.
void Thunderstorm(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, cycle = std::fmod(t, 2.9f), flash = cycle < 0.5f ? std::pow(1 - cycle / 0.5f, 1.6f) : 0.0f;  // one soft-edged flash every 2.9 s
  s.Sky(Mix(0x0C1428, 0x5A6AA8, flash * 0.6f), Mix(0x243654, 0x8A9AD0, flash * 0.6f), Mix(0x3E5470, 0x9AACD8, flash * 0.5f));
  // The lamp's beam, turning behind the clouds' foot.
  const float lx = 0, ly = -12, beam = std::cos(t * 1.1f);
  for (const float side : {-1.0f, 1.0f}) {
    const float reach = side * beam * 190;
    GradientTriangle(s.d, s.P(lx, ly), s.P(lx + reach, ly - 12 - 5 * std::fabs(beam)), s.P(lx + reach, ly + 12 + 5 * std::fabs(beam)), s.C(0xFFF0B0, 0.85f), s.C(0xFFF0B0, 0));
  }
  for (int i = 0; i < 13; ++i) {
    const float x = s.Left() + (s.Right() - s.Left()) * float(i) / 12 + 6 * std::sin(t * 0.25f + float(i));
    s.Cloud(x, -31 + 5 * Hash(i, 291), 2.0f + Hash(i, 292), Mix(i % 2 ? 0x1C2438 : 0x2A344E, 0xA8B4E0, flash * 0.7f), 0.95f);
  }
  if (flash > 0.04f) {  // the bolt: a jagged walk down, a branch
    const int n = int(t / 2.9f);
    const float x0 = (n % 2 ? 48.0f : -46.0f) + 12 * (Hash(n, 293) - 0.5f);
    for (const auto& [w, a, rgb] : {std::tuple{4.6f, 0.35f, 0x8AA8FFu}, std::tuple{1.5f, 1.0f, 0xFFFFFFu}}) {
      ImVec2 p(x0, -30), side(x0, 0);
      for (int i = 0; i < 8; ++i) {
        const ImVec2 q(x0 + 16 * (Hash(i + n * 8, 294) - 0.5f), -30 + 7 * float(i + 1));
        s.Line(p.x, p.y, q.x, q.y, rgb, a * std::min(flash * 2, 1.0f), w), p = q;
        if (i == 3) side = q;
      }
      s.Line(side.x, side.y, side.x + 9, side.y + 7, rgb, a * flash, w * 0.6f), s.Line(side.x + 9, side.y + 7, side.x + 8, side.y + 15, rgb, a * flash, w * 0.5f);
    }
    s.Bloom(x0, 0, 50, 46, 0xC8D4FF, 0.5f * flash);
  }
  s.Wave(17, 3.4f, 74, 12, 0x3E6A8A, 0x16324E, 1), s.Wave(24, 3.8f, 58, -15, 0x2E567A, 0x0E2440, 1);
  // The lighthouse on its rock.
  s.Shape({{-30, 38}, {-24, 25}, {-13, 20}, {13, 19}, {23, 26}, {31, 38}}, 0x2A2E3E), s.Shape({{-24, 25}, {-13, 20}, {4, 20}, {-8, 27}, {-20, 31}}, 0x4A5068);
  s.Shape({{-8.6f, 21}, {8.6f, 21}, {5.6f, -7}, {-5.6f, -7}}, 0xF4F2EA);
  for (int i = 0; i < 3; ++i) {
    const float a = -3 + 9.4f * float(i), b = a + 4.7f, wa = 5.6f + 3 * (a + 7) / 28, wb = 5.6f + 3 * (b + 7) / 28;
    s.Shape({{-wa, a}, {wa, a}, {wb, b}, {-wb, b}}, 0xD8282E);
  }
  s.Shape({{1.6f, -7}, {5.6f, -7}, {8.6f, 21}, {3, 21}}, 0x000000, 0.18f), s.Box(-2, 13, 2, 21, 0x3A2A24, 1, 1.6f);
  s.Box(-8, -9, 8, -6.6f, 0x2A2E3E), s.Box(-5, -17, 5, -9, 0xFFF3B8), s.Line(-1.7f, -17, -1.7f, -9, 0x2A2E3E, 1, 0.9f), s.Line(1.7f, -17, 1.7f, -9, 0x2A2E3E, 1, 0.9f), s.Shape({{-6.6f, -17}, {6.6f, -17}, {0, -25}}, 0xD8282E);
  s.Bloom(lx, ly, 22, 18, 0xFFF0B0, 0.9f);
  for (int i = 0; i < 5; ++i) {  // spray on the rock
    const float f = std::fmod(t * 0.9f + float(i) / 5, 1.0f);
    s.Dot(-26 + 13 * float(i) + 3 * f, 29 - 17 * f * (1.6f - f), 1.9f * (1 - f) + 0.4f, 0xE8F4FF, 0.85f * (1 - f), 8);
  }
  s.Wave(33, 2, 40, 18, 0x4A7A9A, 0x16324E, 0.92f);
  for (int i = 0; i < 70; ++i) {
    const float f = std::fmod(Hash(i, 295) + t * (1.4f + 0.6f * Hash(i, 296)), 1.0f), x = s.Left() + (s.Right() - s.Left() + 20) * Hash(i, 297) - 14 * f, y = -40 + 80 * f;
    s.Line(x, y, x - 1.7f, y + 8, 0xC8DCF4, 0.38f, 0.6f);
  }
  s.Finish(0x0C1428, 0.5f, 0xA8BCF0);
}

// Great Wave: the woodblock one, with a small boat that has made a mistake.
void GreatWave(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, roll = std::sin(t * 1.1f), lift = 1.6f * roll;
  s.Sky(0xD8C8A4, 0xF0E4C8);
  for (int i = 0; i < 5; ++i) s.Oval(s.Across(float(i) / 4), -26 + 8 * Hash(i, 311), 30, 3, 0xC0AE8A, 0.45f, 20);
  s.Dot(58, -17, 9, 0xD84A34, 0.95f, 28);
  const uint32_t deep = 0x16305E, blue = 0x2A5A94, pale = 0x9AC4D8, foam = 0xFBF6EA;
  s.Shape({{14, 24}, {31, 4}, {35, 1}, {39, 4}, {58, 24}}, 0x4A6A94), s.Shape({{27, 8.6f}, {31, 4}, {35, 1}, {39, 4}, {43.6f, 9}, {39, 8}, {36, 11}, {32, 8}}, foam);
  s.Wave(17, 3.2f, 82, 7, pale, blue);
  // The wave: a great curl from the left, dark ribs up its face, claws of foam at its lip.
  const auto P = [&](float x, float y) { return ImVec2(x + 1.5f * roll * (y < 0 ? 1.6f : 0.4f), y - lift * (y < 10 ? 1.0f : 0.3f)); };
  s.Shape({P(-150, 40), P(-150, 4), P(-112, -4), P(-82, -20), P(-56, -33), P(-30, -36), P(-8, -30), P(7, -18), P(11, -5), P(2, -13), P(-10, -17), P(-24, -12), P(-31, 2), P(-27, 18), P(-12, 30), P(14, 40)}, blue);
  s.Shape({P(-150, 40), P(-150, 14), P(-112, 8), P(-78, -8), P(-54, -22), P(-34, -27), P(-20, -24), P(-32, -16), P(-41, 0), P(-37, 20), P(-22, 34), P(-10, 40)}, deep);
  for (int i = 0; i < 6; ++i) {
    const float f = float(i) / 5;
    const ImVec2 a = P(-128 + 88 * f, 38), b = P(-124 + 74 * f, 20 - 8 * f), e = P(-92 + 52 * f, -2 - 14 * f), g = P(-62 + 38 * f, -20 - 7 * f);
    s.Curve(a, b, e, g, pale, 0.9f, 1.5f, 10);
  }
  s.Curve(P(-150, 3), P(-90, -10), P(-60, -42), P(-22, -36), foam, 1, 4.4f, 16), s.Curve(P(-22, -36), P(-4, -33), P(10, -20), P(11, -6), foam, 1, 4.4f, 12);
  for (int i = 0; i < 17; ++i) {
    const float f = float(i) / 16, an = -2.2f + 2.6f * f;
    const ImVec2 p = P(-22 + std::cos(an) * 33 * (0.6f + 0.4f * f), -9 + std::sin(an) * 27), h(p.x + 3.4f * std::sin(t * 1.6f + float(i)) * 0.35f, p.y);
    s.Dot(h.x, h.y, 3.2f - 0.9f * std::fabs(f - 0.5f), foam, 1, 12);
    s.ShapeAt({{-2, 0}, {2, -0.6f}, {3.6f, 4}, {1, 8.6f}, {1.5f, 4.6f}}, h.x, h.y, 0.95f, 0.5f - 0.9f * f, 1, foam), s.Dot(h.x + 3 + 4 * Hash(i, 312), h.y + 7 + 6 * Hash(i, 313), 0.9f, foam, 1, 6);
  }
  // The boat, tipping.
  const float bx = 24, by = 23 + 2.4f * std::sin(t * 1.3f + 1), tip = 0.16f * std::sin(t * 1.3f);
  s.ShapeAt({{-22, -7}, {-15, 0}, {13, 0}, {23, -8}, {17, 5}, {-15, 5}}, bx, by, 1, tip, 1, 0xC89A5A), s.ShapeAt({{-15, 0}, {13, 0}, {14.4f, 1.6f}, {-15.4f, 1.6f}}, bx, by, 1, tip, 1, 0x7A5230);
  for (int i = 0; i < 4; ++i) {
    const float px = -9 + 6 * float(i), qx = bx + px * std::cos(tip), qy = by - 2.4f + px * std::sin(tip);
    s.Dot(qx, qy, 2.6f, 0x2A3A5A, 1, 12), s.Dot(qx, qy - 3.6f, 1.8f, 0xF0CDA0, 1, 10);
  }
  s.Wave(27, 2.6f, 62, -11, blue, deep);
  for (int i = 0; i < 15; ++i) {
    const float x = s.Left() + (s.Right() - s.Left()) * (float(i) + 0.5f) / 15 + 4 * std::sin(t + float(i));
    s.Ring(x, 32, 6, 3, 3.3f, 6.1f, foam, 0.9f, 1, 8);
  }
  for (int i = 0; i < 16; ++i) {
    const ImVec2 p = s.Falling(i, 9, 3, 490);
    s.Dot(p.x, p.y, 0.8f, foam, 0.95f, 6);
  }
  s.Finish(0x16305E, 0.74f, 0x9A7A4A);
}

// Snow Globe: a tiny rink under glass, on the sill by the fairy lights.
void SnowGlobe(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x3A1420, 0x5A2230);
  // The window behind: dusk, panes, frost in the corners.
  s.Box(-70, -40, 70, 24, 0x8A5A3A), s.d->AddRectFilledMultiColor(s.P(-66, -40), s.P(66, 21), s.C(0x1E3A78), s.C(0x1E3A78), s.C(0x6A8AC8), s.C(0x6A8AC8));
  for (int i = 0; i < 26; ++i) {
    const float f = std::fmod(Hash(i, 321) + t * 0.12f, 1.0f);
    s.Dot(-64 + 128 * Hash(i, 322) + 2 * std::sin(t + float(i)), -38 + 58 * f, 0.9f, 0xFFFFFF, 0.8f, 6);
  }
  for (const float x : {-22.0f, 22.0f, -44.0f, 44.0f}) s.Box(x - 1.2f, -40, x + 1.2f, 22, 0x8A5A3A);
  s.Box(s.Left(), 21, s.Right(), 25, 0xC08A5A), s.Floor(25, 0x9A6440, 0x5A3420);
  for (int i = 0; i < 17; ++i) {  // fairy lights
    constexpr uint32_t kBulbs[] = {0xFF4A4A, 0xFFD24A, 0x4AD87A, 0x4AA8FF};
    const float x = s.Left() + (s.Right() - s.Left()) * float(i) / 16, y = -31 + 4 * std::fabs(std::sin(float(i) * 1.5708f)), on = 0.6f + 0.4f * std::sin(t * 3 + float(i) * 2);
    s.Bloom(x, y, 8, 8, kBulbs[i % 4], 0.6f * on), s.Oval(x, y, 1.7f, 2.5f, kBulbs[i % 4], 0.6f + 0.4f * on, 10);
  }
  s.Oval(0, 34, 32, 3.4f, 0x2A1210, 0.5f, 26);
  s.Shape({{-24, 20}, {24, 20}, {29, 34}, {-29, 34}}, 0x7A2A1E), s.Shape({{-24, 20}, {24, 20}, {25.4f, 24}, {-25.4f, 24}}, 0xC8923A), s.Shape({{-28, 31}, {28, 31}, {29, 34}, {-29, 34}}, 0xC8923A);
  s.Text("HOME ICE", 0, 27.6f, 6.4f, 0xFFE3A0);
  // Inside: night, pines, a cabin, the ice, a skater going round.
  const float gy = -7, R = 28;
  s.Dot(0, gy, R, 0x24508A, 1, 44), s.Bloom(0, gy - 4, 28, 24, 0x9AD0FF, 0.55f);
  s.Shape({{-25, 5}, {-14, -3}, {0, 3}, {13, -5}, {25, 5}}, 0xC8DCF2);
  for (int i = 0; i < 5; ++i) {
    constexpr float kX[] = {-19, -13, 12, 18, 22}, kH[] = {17, 13, 18, 14, 10};
    for (int k = 0; k < 3; ++k) {
      const float top = 5 - kH[i] + float(k) * kH[i] * 0.25f, w = kH[i] * (0.16f + 0.08f * float(k));
      s.Tri({kX[i], top}, {kX[i] + w, top + kH[i] * 0.42f}, {kX[i] - w, top + kH[i] * 0.42f}, 0x1E5A48), s.Tri({kX[i], top}, {kX[i] + w * 0.5f, top + kH[i] * 0.2f}, {kX[i] - w * 0.5f, top + kH[i] * 0.2f}, 0xF4FAFF);
    }
  }
  s.Box(-7, -4, 6, 5, 0x8A5230), s.Shape({{-9.4f, -3}, {-0.5f, -11}, {8.4f, -3}}, 0xF4FAFF), s.Box(-4.6f, -1.6f, -1, 2, 0xFFD87A), s.Box(1.4f, -1, 4.2f, 5, 0x4A2A1A);
  ImVec2 ice[24];  // the globe's lower part, as ice
  int n = 0;
  for (int i = 0; i < 24; ++i) {
    const float an = 0.41f + (3.1416f - 0.82f) * float(i) / 23;
    ice[n++] = s.P(std::cos(an) * R, gy + std::sin(an) * R);
  }
  FillShape(s.d, ice, n, s.C(0xF0F8FF)), s.Oval(0, 10.6f, 19, 5, 0xB8DCF4, 1, 28), s.Ring(0, 10.6f, 19, 5, 0, 6.2832f, 0xD0102A, 0.8f, 0.8f, 28), s.Line(0, 5.8f, 0, 15.4f, 0xD0102A, 0.8f, 0.8f);
  const float an = t * 1.2f, kx = 13 * std::cos(an), ky = 11 + 2.8f * std::sin(an), dir = std::sin(an) > 0 ? -1.0f : 1.0f;
  s.Line(kx, ky, kx - dir * 2, ky - 3, 0x1E2A4A, 1, 1.2f), s.Line(kx + dir, ky, kx, ky - 3, 0x1E2A4A, 1, 1.2f), s.Box(kx - 1.7f, ky - 7.4f, kx + 1.7f, ky - 2.6f, 0xD8232F, 1, 1), s.Dot(kx, ky - 9, 1.7f, 0xF4C8A0, 1, 10), s.Line(kx + dir, ky - 5.4f, kx + dir * 5.4f, ky + 0.2f, 0x6A4228, 1, 0.8f);
  for (int i = 0; i < 40; ++i) {  // the snow, stirred
    const float f = std::fmod(Hash(i, 323) + t * (0.10f + 0.08f * Hash(i, 324)), 1.0f), y = gy - R + 2 * R * 0.86f * f, half = std::sqrt(std::max(R * R - (y - gy) * (y - gy), 0.0f)) - 1.4f;
    s.Dot(half * std::sin(6.28f * Hash(i, 325) + t * 0.7f), y, 0.6f + 0.5f * Hash(i, 326), 0xFFFFFF, 1, 6);
  }
  s.Circle(0, gy, R, 0xE8F6FF, 0.95f, 1.5f, 48), s.Ring(0, gy, R - 4, R - 4, 3.5f, 4.4f, 0xFFFFFF, 0.8f, 2.4f, 12), s.Ring(0, gy, R - 4, R - 4, 0.5f, 0.9f, 0xFFFFFF, 0.5f, 1.6f, 6);
  s.Finish(0x3A1420, 0.62f, 0xFFD87A);
}

// Hot Air Balloons: sunrise, burners going, no hurry.
void HotAirBalloons(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x5AA8F0, 0xFFD0A8, 0xFFF0C8, 0.72f);
  s.Bloom(-34, 22, 80, 46, 0xFFF6C8, 0.85f), s.Dot(-34, 16, 11, 0xFFFBE0, 1, 28);
  for (int i = 0; i < 7; ++i) s.Cloud(s.Across(std::fmod(Hash(i, 331) + 0.010f * t, 1.0f)), -24 + 34 * Hash(i, 332), 0.7f + 0.7f * Hash(i, 333), 0xFFFFFF, 0.8f);
  s.Wave(18, 4, 120, 0, 0x8AB8A0, 0x5A9A88), s.Wave(25, 3.4f, 84, 0, 0x5AA05A, 0x2E7A4A, 1, 37, 2), s.Wave(32, 2, 66, 0, 0x3A8A4A, 0x1E5A34, 1, 40, 4);
  const auto balloon = [&](float x, float y, float r, const uint32_t (&cols)[3], float seed) {
    y += r * 0.10f * std::sin(t * 0.9f + seed), x += r * 0.06f * std::sin(t * 0.6f + seed);
    // Half-width at depth f (0 crown .. 1 mouth): a round top drawn in to the skirt.
    const auto half = [&](float f) { return r * (f < 0.42f ? std::sqrt(std::max(0.0f, 1 - std::pow((0.42f - f) / 0.42f, 2.0f))) : 0.2f + 0.8f * std::pow(std::max(std::cos((f - 0.42f) / 0.58f * 1.5708f), 0.0f), 0.75f)); };
    constexpr int kGores = 8, kSlices = 9;
    const float tall = r * 2.3f, y0 = y - tall * 0.5f;
    for (int g = 0; g < kGores; ++g) {
      const float a0 = std::sin(-1.5708f + 3.1416f * float(g) / kGores), a1 = std::sin(-1.5708f + 3.1416f * float(g + 1) / kGores), lit = 0.18f - 0.36f * std::fabs((float(g) + 0.5f) / kGores - 0.38f);
      ImVec2 pts[2 * (kSlices + 1)];
      for (int i = 0; i <= kSlices; ++i) {
        const float f = float(i) / kSlices;
        pts[i] = s.P(x + half(f) * a1, y0 + tall * f), pts[2 * kSlices + 1 - i] = s.P(x + half(f) * a0, y0 + tall * f);
      }
      const uint32_t rgb = cols[g % 3];
      FillShape(s.d, pts, 2 * (kSlices + 1), s.C(lit > 0 ? Mix(rgb, 0xFFFFFF, lit * 1.6f) : Mix(rgb, 0x1E1030, -lit * 1.6f)));
    }
    const float mouth = y0 + tall, by = mouth + r * 0.42f, burn = std::max(0.0f, std::sin(t * 1.3f + seed * 2));
    for (const float side : {-1.0f, 1.0f}) s.Line(x + side * r * 0.2f, mouth, x + side * r * 0.17f, by, 0x5A3A24, 1, r * 0.035f);
    if (burn > 0.2f) s.Bloom(x, mouth + r * 0.02f, r * 0.5f, r * 0.5f, 0xFFB03A, 0.8f * burn), s.Shape({{x - r * 0.07f, mouth + r * 0.24f}, {x + r * 0.07f, mouth + r * 0.24f}, {x, mouth - r * 0.3f * burn}}, 0xFFE27A);
    s.Box(x - r * 0.2f, by, x + r * 0.2f, by + r * 0.26f, 0xA8703A, 1, r * 0.05f), s.Box(x - r * 0.23f, by, x + r * 0.23f, by + r * 0.07f, 0x6A4220, 1, r * 0.03f);
  };
  constexpr uint32_t kA[3] = {0xE8283A, 0xFFF4E0, 0xFFB82E}, kB[3] = {0x2A6AD8, 0xFFE24A, 0x2AB8E8}, kC[3] = {0x8A4AD8, 0xFF8AC0, 0xFFF4E0}, kD[3] = {0x2AA86A, 0xFFF4E0, 0xFF8A3A};
  balloon(-52, 2, 9, kB, 1), balloon(74, -14, 8, kD, 2.4f), balloon(44, 6, 12, kC, 3.6f), balloon(-90, -10, 7, kC, 5), balloon(102, 8, 9, kA, 4.2f);
  balloon(0, -7, 23, kA, 0);
  for (int i = 0; i < 5; ++i) {  // birds
    const float x = -38 + 7 * float(i) + 3 * t, y = -25 + 2.4f * std::fabs(float(i) - 2), f = 1.6f * std::sin(t * 7 + float(i));
    s.Line(x - 2.6f, y - f, x, y, 0x3A4A6A, 0.9f, 0.8f), s.Line(x, y, x + 2.6f, y - f, 0x3A4A6A, 0.9f, 0.8f);
  }
  s.Finish(0x2A5A94, 0.66f, 0xFFFFFF);
}

// Comic Pow: a panel from the good part of the fight.
void ComicPow(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  const int n = int(t / 1.5f);
  const float f = std::fmod(t, 1.5f), pop = f < 0.18f ? 0.7f + 0.42f * f / 0.18f : 1.12f - 0.12f * std::min((f - 0.18f) / 0.12f, 1.0f);
  constexpr uint32_t kBack[] = {0x2AB8F0, 0xFFD62E, 0xF05A9A, 0x7ADB4A}, kRays[] = {0x1A8AD0, 0xFFB01E, 0xD02E78, 0x4AB82E};
  constexpr const char* kWords[] = {"POW!", "SNIPE!", "BAM!", "DANGLE!"};
  s.Sky(kBack[n % 4], kBack[n % 4]);
  for (int i = 0; i < 18; ++i) {
    const float a0 = 6.2832f * float(i) / 18 + 0.06f * t;
    s.Tri({0, 0}, {std::cos(a0) * 330, std::sin(a0) * 330}, {std::cos(a0 + 0.175f) * 330, std::sin(a0 + 0.175f) * 330}, kRays[n % 4]);
  }
  for (int r = 0; r < 12; ++r)  // halftone, bigger toward the bottom
    for (int i = 0; i < 48; ++i) {
      const float x = s.Left() + 6.6f * float(i) * ((s.Right() - s.Left()) / 316) + (r % 2 ? 3.3f : 0.0f), y = 4 + 3.2f * float(r), d = 0.13f * float(r + 1);
      s.Dot(x, y, d, 0x14141C, 0.55f, 6);
    }
  const auto burst = [&](float R, float dent, float turn, uint32_t rgb, int seed) {
    ImVec2 pts[36];
    for (int i = 0; i < 36; ++i) {
      const float an = 6.2832f * float(i) / 36 + turn, rr = (i % 2 ? dent : 0.88f + 0.24f * Hash(i + seed, 341)) * R * pop;
      pts[i] = s.P(std::cos(an) * rr * 1.5f, std::sin(an) * rr);
    }
    FillShape(s.d, pts, 36, s.C(rgb));
  };
  const float turn = 0.05f * std::sin(t * 9) * (f < 0.4f ? 1.0f : 0.2f);
  burst(38, 0.72f, turn, 0x14141C, n * 7), burst(34.6f, 0.72f, turn, 0xE8283A, n * 7), burst(28, 0.72f, turn, 0xFFF04A, n * 7), burst(22.5f, 0.78f, turn, 0xFFFFFF, n * 7);
  const float size = (n % 2 ? 20.0f : 28.0f) * pop;
  for (const ImVec2& o : {ImVec2(-1.3f, 0), ImVec2(1.3f, 0), ImVec2(0, -1.3f), ImVec2(0, 1.3f), ImVec2(2.4f, 2.4f), ImVec2(1.6f, 1.6f)}) s.Text(kWords[n % 4], o.x, o.y, size, 0x14141C);
  s.Text(kWords[n % 4], 0, 0, size, 0xE8283A);
  for (int i = 0; i < 4; ++i) {  // bits thrown off
    const float an = 0.8f + 1.5708f * float(i) + 0.4f * Hash(i + n, 342), r = 50 + 40 * f;
    Star5(s.d, s.P(std::cos(an) * r * 1.2f, std::sin(an) * r * 0.5f), 6.4f * s.u, t * 3, s.C(0x14141C)), Star5(s.d, s.P(std::cos(an) * r * 1.2f, std::sin(an) * r * 0.5f), 4.4f * s.u, t * 3, s.C(0xFFFFFF));
  }
  s.Frame(s.Left(), -37, s.Right(), 37, 0x14141C, 1, 3);
  s.Finish(0x14141C, 0.66f, 0x14141C, 1);
}

// Chalk Talk: the play that always works on the board.
void ChalkTalk(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x1E4A3A, 0x173A30);
  for (int i = 0; i < 16; ++i) s.Tilted(s.Across(Hash(i, 351)), -34 + 68 * Hash(i, 352), 26 + 20 * Hash(i, 353), 5, -0.2f + 0.3f * Hash(i, 354), 0xFFFFFF, 0.022f, 18);
  const uint32_t chalk = 0xF2F4EC;
  const auto rough = [&](float x0, float y0, float x1, float y1, uint32_t rgb, float a, float thick) {  // a chalk stroke: a few passes
    s.Line(x0, y0, x1, y1, rgb, a * 0.8f, thick), s.Line(x0 + 0.5f, y0 + 0.4f, x1 - 0.4f, y1 + 0.5f, rgb, a * 0.4f, thick * 0.6f);
  };
  // Half a rink.
  for (const float x : {-64.0f, 64.0f}) rough(x, -37, x, 37, 0x8AB8FF, 0.75f, 1.6f);
  rough(0, -37, 0, 37, 0xFF9A8A, 0.7f, 1.4f), s.Circle(0, 0, 17, 0x8AB8FF, 0.6f, 1, 36);
  for (const float y : {-20.0f, 20.0f}) s.Circle(92, y, 12, 0xFF9A8A, 0.6f, 1, 26), s.Circle(-92, y, 12, 0xFF9A8A, 0.6f, 1, 26);
  // The play, drawn stroke by stroke over four seconds, then held, then again.
  const float p = std::fmod(t + 1.6f, 6.0f) / 4.0f;
  const auto part = [&](float from, float to) { return std::clamp((p - from) / (to - from), 0.0f, 1.0f); };
  const auto mark = [&](float x, float y, bool cross, float at, uint32_t rgb) {
    const float g = part(at, at + 0.07f);
    if (g <= 0) return;
    if (cross) rough(x - 4, y - 4, x - 4 + 8 * g, y - 4 + 8 * g, rgb, 1, 1.8f), rough(x + 4, y - 4, x + 4 - 8 * g, y - 4 + 8 * g, rgb, 1, 1.8f);
    else s.Ring(x, y, 4.6f, 4.6f, -1.2f, -1.2f + 6.2832f * g, rgb, 1, 1.8f, 18), s.Ring(x + 0.5f, y + 0.4f, 4.4f, 4.7f, -1, -1 + 6 * g, rgb, 0.4f, 1, 14);
  };
  mark(-34, 18, false, 0.00f, 0xFFE27A), mark(-24, -22, false, 0.08f, 0xFFE27A), mark(6, 23, false, 0.16f, 0xFFE27A);
  mark(-6, -7, true, 0.24f, chalk), mark(25, 9, true, 0.32f, chalk), mark(28, -19, true, 0.40f, chalk);
  const auto route = [&](ImVec2 a, ImVec2 b, ImVec2 e, ImVec2 g, float from, float to, uint32_t rgb, bool dashed) {
    const float k = part(from, to);
    constexpr int kSteps = 26;
    ImVec2 was = a, dir(1, 0);
    for (int i = 1; i <= kSteps && float(i) / kSteps <= k; ++i) {
      const float f = float(i) / kSteps, q = 1 - f;
      const ImVec2 now(q * q * q * a.x + 3 * q * q * f * b.x + 3 * q * f * f * e.x + f * f * f * g.x, q * q * q * a.y + 3 * q * q * f * b.y + 3 * q * f * f * e.y + f * f * f * g.y);
      if (!dashed || i % 3) rough(was.x, was.y, now.x, now.y, rgb, 1, 1.7f);
      dir = ImVec2(now.x - was.x, now.y - was.y), was = now;
    }
    if (k > 0) {  // its arrowhead
      const float an = std::atan2(dir.y, dir.x);
      for (const float side : {-2.6f, 2.6f}) rough(was.x, was.y, was.x + std::cos(an + side) * 7, was.y + std::sin(an + side) * 7, rgb, 1, 1.7f);
    }
  };
  route({-29, 17}, {-16, 4}, {-20, -12}, {-22, -15}, 0.48f, 0.62f, 0xFFE27A, true);
  route({-18, -23}, {0, -36}, {14, -30}, {16, -6}, 0.62f, 0.80f, 0xFFE27A, false);
  route({11, 22}, {26, 30}, {40, 20}, {45, -1}, 0.66f, 0.84f, 0xFFE27A, false);
  route({17, -5}, {24, -4}, {30, -4}, {41, -3}, 0.84f, 0.92f, 0xFF9A8A, true);
  if (p > 0.93f) {
    const float g = part(0.93f, 0.99f);
    s.Text("GOAL!", 57, -20, 11 * (0.7f + 0.3f * g), 0xFFE27A, g), rough(44, -13, 44 + 26 * g, -14, 0xFFE27A, g, 1.6f);
  }
  s.Frame(s.Left(), -37, s.Right(), 37, 0x9A6A3E, 1, 3.4f);
  for (int i = 0; i < 3; ++i) s.Box(-20 + 13 * float(i), 34.4f, -10 + 13 * float(i), 36.6f, i == 1 ? 0xFFE27A : i ? 0xFF9A8A : chalk, 1, 1);
  s.Finish(0x10291F, 0.55f, 0xC08A5A, 0.9f);
}

}  // namespace nhl::ui::scorer_backgrounds
