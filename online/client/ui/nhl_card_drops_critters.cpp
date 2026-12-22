// The random card backgrounds with creatures and food in them (nhl_card_drops.h).

#include "online/client/ui/nhl_card_draw.h"
#include "online/client/ui/nhl_card_drops.h"

namespace nhl::ui::scorer_backgrounds {
namespace {

// A hockey stick from its butt end (x, y), `len` long, turned by `turn` (0: straight down, blade to +x * flip).
void Stick(const Scene& s, float x, float y, float len, float turn, float flip = 1, uint32_t shaft = 0xC98A4B) {
  s.ShapeAt({{-0.9f, 0}, {0.9f, 0}, {0.9f, len}, {-0.9f, len}}, x, y, 1, turn, flip, shaft);
  s.ShapeAt({{-0.9f, len - 1}, {0.9f, len - 1.5f}, {8, len + 0.2f}, {8.4f, len + 2.6f}, {-0.6f, len + 1.6f}}, x, y, 1, turn, flip, 0x1C1C24);
  s.ShapeAt({{-0.95f, 0}, {0.95f, 0}, {0.95f, 4}, {-0.95f, 4}}, x, y, 1, turn, flip, 0xF4F4F4);
}

void Bubbles(const Scene& s, int n, uint32_t rgb, float a) {
  for (int i = 0; i < n; ++i) {
    const ImVec2 p = s.Falling(i, 11, 2, 420);
    const float r = 0.9f + 2.2f * Hash(i, 426);
    s.Circle(p.x, -p.y, r, rgb, a, 0.5f, 12);
    s.Dot(p.x - r * 0.35f, -p.y - r * 0.35f, r * 0.22f, 0xFFFFFF, a, 6);
  }
}

// A rubber duck sitting on (x, y), `k` big, looking left (flip -1: right).
void Duck(const Scene& s, float x, float y, float k, float flip, uint32_t body = 0xFFD02E) {
  const uint32_t shade = Mix(body, 0xC05A00, 0.35f), light = Mix(body, 0xFFFFFF, 0.45f);
  const auto X = [&](float v) { return x + v * k * flip; };
  s.ShapeAt({{9, -7}, {19, -15}, {17, -3}}, x, y, k, 0, flip, body);
  s.Oval(X(2), y - 6 * k, 15 * k, 9 * k, body, 1, 24);
  s.Oval(X(2), y - 2.5f * k, 13 * k, 5 * k, shade, 0.45f, 20);
  s.Tilted(X(5), y - 8 * k, 8 * k, 4.5f * k, -0.25f * flip, shade, 0.55f);
  s.Tilted(X(5), y - 9 * k, 7.4f * k, 3.8f * k, -0.25f * flip, light, 0.55f);
  s.Dot(X(-6), y - 18 * k, 8.4f * k, body, 1, 22);
  s.Dot(X(-7.5f), y - 21 * k, 3.6f * k, light, 0.6f, 14);
  s.ShapeAt({{-12, -19}, {-20, -18.2f}, {-20.5f, -16.6f}, {-12, -14}}, x, y, k, 0, flip, 0xFF7A1A);
  s.ShapeAt({{-12, -16.4f}, {-20.4f, -16.9f}, {-12, -15.7f}}, x, y, k, 0, flip, 0xB84A00);
  s.Eye(X(-9), y - 20 * k, 2.1f * k, -flip, 0);
}
}  // namespace

// Duck Pond: a bath full of bubbles, a big rubber duck in it and her ducklings bobbing past.
void DuckPond(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x2FA8C9, 0x8FE3EA);
  for (int i = 0; i < 40; ++i) {  // bathroom tiles
    const float x = s.Left() + float(i) * 13;
    if (x < s.Right()) s.Line(x, -37, x, 10, 0xFFFFFF, 0.16f, 0.7f);
  }
  for (float y = -28; y < 10; y += 13) s.Line(s.Left(), y, s.Right(), y, 0xFFFFFF, 0.16f, 0.7f);
  s.Wave(12, 1.6f, 60, 7, 0x59C8E8, 0x2B8FC8, 1);
  for (int i = 0; i < 3; ++i) {
    const float x = 38 + float(i) * 22, b = std::sin(t * 2.2f + float(i) * 1.1f) * 1.4f;
    Duck(s, x, 21 + b, 0.46f, 1, i == 1 ? 0xFF8FB8 : i == 2 ? 0x8DE86A : 0xFFD02E);
  }
  const float x3 = -52;
  Duck(s, x3, 23 + std::sin(t * 2 + 4) * 1.4f, 0.5f, -1, 0x9AD0FF);
  Duck(s, 0, 24 + std::sin(t * 1.8f) * 1.8f, 1.35f, 1);
  s.Wave(21, 1.8f, 46, -10, 0x6FD8F2, 0x1F7DBA, 0.82f);
  for (int i = 0; i < 26; ++i) {  // foam along the waterline
    const float x = s.Across(Hash(i, 1)), r = 2 + 4.5f * Hash(i, 2);
    s.Dot(x, 37 - r * 0.3f + std::sin(t * 1.4f + float(i)) * 0.8f, r, 0xFFFFFF, 0.9f, 14);
    s.Dot(x - r * 0.3f, 36 - r * 0.6f, r * 0.3f, 0xCFF4FF, 0.9f, 8);
  }
  Bubbles(s, 14, 0xFFFFFF, 0.75f);
  s.Finish(0x0A4C6E, 0.62f, 0xC8F6FF);
}

// Shark Week: a grinning shark after a hockey puck of a fish, light coming down through the water.
void SharkWeek(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, y = std::sin(t * 1.5f) * 2.5f, wag = std::sin(t * 5);
  s.Sky(0x1C9ED6, 0x0A4F96, 0x04214F, 0.45f);
  for (int i = 0; i < 6; ++i) {  // shafts of light
    const float x = s.Across(float(i) / 6) + 6 * std::sin(t * 0.5f + float(i));
    GradientQuad(s.d, s.P(x, -37), s.P(x + 9, -37), s.P(x - 6, 37), s.P(x - 26, 37), s.C(0xBFF2FF, 0.26f), s.C(0xBFF2FF, 0.26f),
                 s.C(0xBFF2FF, 0), s.C(0xBFF2FF, 0));
  }
  for (int i = 0; i < 9; ++i) {  // sea weed
    const float x = s.Across((float(i) + 0.4f) / 9), h = 10 + 12 * Hash(i, 10), w = 4 * std::sin(t * 1.2f + float(i));
    s.Curve({x, 38}, {x + 3, 38 - h * 0.4f}, {x - 3 + w, 38 - h * 0.7f}, {x + w, 38 - h}, i % 2 ? 0x0E7A5A : 0x14905C, 0.9f, 2.4f, 8);
  }
  const float k = 1.0f;
  // Tail, body, belly, fins.
  s.ShapeAt({{26, 0}, {42, -17 + wag * 2}, {37, 0 + wag}, {41, 13 + wag * 2}}, 0, y, k, 0, 1, 0x4C6A86);
  s.Shape({{-31, y - 5}, {-22, y - 13}, {-8, y - 16}, {8, y - 14}, {22, y - 7}, {33, y - 1}, {33, y + 3}, {18, y + 9}, {2, y + 14}, {-14, y + 14}, {-27, y + 6}},
          0x5F82A2);
  s.Shape({{-27, y + 5}, {-12, y + 5}, {8, y + 4}, {31, y + 2}, {18, y + 9}, {2, y + 14}, {-14, y + 14}}, 0xE8F1F6);
  s.Shape({{-6, y - 15}, {8, y - 32}, {11, y - 13}}, 0x4C6A86);
  s.ShapeAt({{-4, 8}, {12, 24}, {8, 8}}, 0, y, k, 0.08f * wag, 1, 0x4C6A86);
  s.Shape({{-28, y - 8}, {-20, y - 13}, {-8, y - 16}, {6, y - 14.5f}, {-8, y - 13}, {-20, y - 9.5f}}, 0x86A8C4, 0.8f);
  // The grin: a dark mouth, two rows of teeth.
  s.Shape({{-28.5f, y + 1}, {-18, y + 3}, {-9, y + 0.5f}, {-13, y + 8}, {-20, y + 10}, {-26, y + 6}}, 0x5A0F24);
  for (int i = 0; i < 6; ++i) {
    const float x = -27 + float(i) * 3.1f;
    s.Tri({x, y + 1.2f}, {x + 3, y + 1.5f}, {x + 1.5f, y + 4.6f}, 0xFFFFFF);
    if (i > 0 && i < 5) s.Tri({x, y + 8.6f}, {x + 3, y + 8.9f}, {x + 1.5f, y + 5.8f}, 0xFFFFFF);
  }
  s.Eye(-19, y - 5.5f, 2.8f, -1, 0.2f);
  s.Line(-23, y - 10, -16, y - 7.6f, 0x33495F, 1, 1.5f);
  for (int i = 0; i < 3; ++i) s.Line(2 + float(i) * 3, y - 5, 1 + float(i) * 3, y + 2, 0x3C566E, 1, 1);
  // The fish, swimming for it.
  for (int i = 0; i < 4; ++i) {
    const float fx = -48 - float(i) * 13, fy = y * 0.5f + 11 * std::sin(float(i) * 2.2f) + std::sin(t * 6 + float(i)) * 1.2f;
    const uint32_t col = i % 2 ? 0xFFC83A : 0xFF7A3A;
    s.Tri({fx + 3, fy}, {fx + 8, fy - 3.5f}, {fx + 8, fy + 3.5f}, Mix(col, 0x000000, 0.2f));
    s.Oval(fx, fy, 5, 3.2f, col, 1, 16);
    s.Eye(fx - 2.4f, fy - 0.8f, 1.2f, 1, 0);
  }
  Bubbles(s, 12, 0xD8F6FF, 0.6f);
  s.Finish(0x04214F, 0.55f, 0x7FD8FF);
}

// Space Cat: an orange cat in a space helmet, adrift between a ringed planet and a ball of yarn.
void SpaceCat(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, bob = std::sin(t * 1.1f) * 2.2f, sway = std::sin(t * 0.8f) * 0.06f;
  s.Sky(0x0B0726, 0x2B1259, 0x5A1E7C);
  s.Bloom(-40, 10, 60, 34, 0xE04FC0, 0.30f);
  s.Bloom(60, -14, 60, 30, 0x3F7BFF, 0.35f);
  s.Stars(46, 37);
  // The planet and its ring.
  const float px = 58, py = -10;
  s.Ring(px, py, 27, 6, 3.1416f, 6.2832f, 0xFFD9A0, 0.8f, 2.6f, 18);
  s.Dot(px, py, 15, 0xFF9A5A, 1, 30);
  s.Oval(px - 1, py - 5, 13.4f, 2.2f, 0xFFC38A, 0.8f, 20);
  s.Oval(px + 1, py + 4, 13.8f, 2.6f, 0xD9663A, 0.7f, 20);
  s.Ring(px, py, 27, 6, 0, 3.1416f, 0xFFE8C4, 1, 2.6f, 18);
  // The yarn, its thread to the paw.
  const float yx = -47, yy = 9 + std::sin(t * 1.4f) * 3;
  s.Curve({-13, 18 + bob}, {-26, 32}, {-36, 0}, {yx, yy}, 0x6FF0D0, 0.9f, 1, 16);
  s.Dot(yx, yy, 8, 0x37D6B4, 1, 22);
  for (int i = 0; i < 3; ++i) s.Ring(yx, yy, 7.6f, 2.5f + 2 * float(i), 0.4f + t, 3.5f + t, 0xA8FFE8, 0.8f, 0.8f, 10);
  // The suit: body, arms, a flag patch; it sways as it floats.
  s.Tilted(0, 27 + bob, 15, 14, sway, 0xE9EDF5, 1, 26);
  s.Tilted(4, 30 + bob, 11, 11, sway, 0xBAC3D6, 0.6f, 22);
  s.Tilted(-15, 21 + bob, 8, 4.6f, 0.6f + 0.2f * std::sin(t * 2), 0xE9EDF5);
  s.Tilted(16, 17 + bob, 9, 4.6f, -0.8f + 0.3f * std::sin(t * 2.6f), 0xE9EDF5);
  s.Dot(21.5f, 10.5f + bob + 1.5f * std::sin(t * 2.6f), 4, 0xF08A2E, 1, 14);
  s.Box(-5, 23 + bob, 5, 29 + bob, 0x2A3350, 1, 1);
  for (int i = 0; i < 3; ++i) s.Dot(-3 + 3 * float(i), 26 + bob, 1, i == int(t * 3) % 3 ? 0x6FFF9A : 0xFF5A5A, 1, 8);
  // The head: ears, stripes, muzzle, eyes; then the glass.
  const float y = -7 + bob;
  for (const float side : {-1.0f, 1.0f}) {
    s.Tri({side * 14, y - 4}, {side * 12.5f, y - 20}, {side * 3, y - 11}, 0xF08A2E);
    s.Tri({side * 12.4f, y - 7}, {side * 11.4f, y - 16}, {side * 6, y - 10.6f}, 0xFFB7C4);
  }
  s.Oval(0, y, 15.5f, 13, 0xF59A3C, 1, 28);
  for (int i = -1; i <= 1; ++i) s.Tri({float(i) * 4.4f - 1.4f, y - 12.6f}, {float(i) * 4.4f + 1.4f, y - 12.6f}, {float(i) * 3.4f, y - 6.4f}, 0xC05A12);
  s.Oval(0, y + 6, 7.5f, 5, 0xFFF1DE, 1, 18);
  s.Eye(-6.4f, y - 1.4f, 3.7f, std::sin(t * 0.9f), 0, 0x123A2A);
  s.Eye(6.4f, y - 1.4f, 3.7f, std::sin(t * 0.9f), 0, 0x123A2A);
  s.Tri({-1.7f, y + 3}, {1.7f, y + 3}, {0, y + 5}, 0xE8627A);
  s.Ring(-1.7f, y + 5, 1.7f, 1.8f, 0, 3.1416f, 0x7A3A10, 1, 0.7f, 6);
  s.Ring(1.7f, y + 5, 1.7f, 1.8f, 0, 3.1416f, 0x7A3A10, 1, 0.7f, 6);
  for (const float side : {-1.0f, 1.0f})
    for (int i = 0; i < 2; ++i) s.Line(side * 6.5f, y + 5 + float(i) * 1.8f, side * 15, y + 3.6f + float(i) * 3.6f, 0xFFFFFF, 0.8f, 0.5f);
  s.Dot(0, y, 22, 0xA8D8FF, 0.16f, 34);
  s.Circle(0, y, 22, 0xF4F8FF, 0.95f, 2, 36);
  s.Ring(0, y, 18.4f, 18.4f, 3.5f, 4.5f, 0xFFFFFF, 0.8f, 1.8f, 10);
  s.Finish(0x0B0726, 0.55f, 0xC9A6FF);
}

namespace {
// A penguin on its feet at (x, y).
void Penguin(const Scene& s, float x, float y, float k, float lean, float flap) {
  const auto at = [&](float px, float py) {
    const float cs = std::cos(lean), sn = std::sin(lean);
    return ImVec2(x + (px * cs - py * sn) * k, y + (px * sn + py * cs) * k);
  };
  const auto oval = [&](float px, float py, float rx, float ry, uint32_t col, float turn = 0) {
    const ImVec2 p = at(px, py);
    s.Tilted(p.x, p.y, rx * k, ry * k, lean + turn, col, 1, 22);
  };
  oval(-5, 0, 4.5f, 2, 0xFF9A2E), oval(5, 0, 4.5f, 2, 0xFF9A2E);
  oval(-12, -17, 3.4f, 9, 0x1B2233, 0.35f + flap), oval(12, -17, 3.4f, 9, 0x1B2233, -0.35f - flap);
  oval(0, -16, 12, 16, 0x222B40);
  oval(0, -13, 8.6f, 12, 0xF7FBFF);
  oval(0, -32, 9.5f, 9, 0x222B40);
  oval(-3.6f, -31, 4.4f, 5, 0xF7FBFF), oval(3.6f, -31, 4.4f, 5, 0xF7FBFF);
  const ImVec2 e0 = at(-3.4f, -32.5f), e1 = at(3.4f, -32.5f);
  s.Eye(e0.x, e0.y, 1.8f * k), s.Eye(e1.x, e1.y, 1.8f * k);
  const ImVec2 b0 = at(-2.6f, -29.5f), b1 = at(2.6f, -29.5f), b2 = at(0, -26);
  s.Tri(b0, b1, b2, 0xFF9A2E);
}
}  // namespace

// Penguin Slide: a penguin in a scarf with her stick, the others tobogganing past on their bellies.
void PenguinSlide(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x5AB4F0, 0xD8F3FF);
  s.Bloom(40, -30, 50, 30, 0xFFFFFF, 0.7f);
  for (int i = 0; i < 6; ++i) {  // icebergs
    const float x = s.Across(float(i) / 5), h = 14 + 16 * Hash(i, 21), w = 16 + 10 * Hash(i, 22);
    s.Tri({x - w, 14}, {x - 2, 12 - h}, {x + w, 14}, 0xBFE4FA);
    s.Tri({x - 2, 12 - h}, {x + w, 14}, {x + 3, 14}, 0x8FC6EA);
  }
  s.Wave(12, 2.5f, 130, 0, 0xF6FCFF, 0xA9D4F2);
  for (int i = 0; i < 3; ++i) {  // the sliders: belly down, spray behind
    const float x = 90 - std::fmod(t * (42 + 9 * float(i)) + float(i) * 66, 190.0f), y = 13 + float(i) * 3.4f, k = 0.62f + 0.12f * float(i);
    for (int j = 0; j < 6; ++j) {
      const float f = Hash(j + int(t * 12) * 7, 23 + i);
      s.Dot(x + (13 + 12 * f) * k, y + (2 - 8 * Hash(j + int(t * 12), 24)) * k, 1.6f * (1 - f) + 0.4f, 0xFFFFFF, 0.95f, 8);
    }
    s.Oval(x, y, 13 * k, 6 * k, 0x222B40, 1, 22);
    s.Oval(x - 1 * k, y + 2.4f * k, 11 * k, 3.8f * k, 0xF7FBFF, 1, 18);
    s.Dot(x - 12 * k, y - 4 * k, 6 * k, 0x222B40, 1, 16);
    s.Dot(x - 14 * k, y - 3.4f * k, 3.4f * k, 0xF7FBFF, 1, 12);
    s.Eye(x - 14 * k, y - 4.6f * k, 1.5f * k, -1, 0);
    s.Tri({x - 16.6f * k, y - 4 * k}, {x - 16.6f * k, y - 1.6f * k}, {x - 21 * k, y - 2.4f * k}, 0xFF9A2E);
    s.Tilted(x + 3 * k, y - 5 * k, 7 * k, 2 * k, -0.5f + 0.3f * std::sin(t * 9 + float(i)), 0x1B2233);
    s.Tri({x + 11 * k, y - 2 * k}, {x + 19 * k, y - 4 * k}, {x + 18 * k, y + 1 * k}, 0xFF9A2E);
  }
  const float lean = 0.05f * std::sin(t * 2.4f);
  s.Oval(0, 34, 15, 2.4f, 0x6FA8D0, 0.6f);
  Penguin(s, 0, 33, 1.32f, lean, 0.18f * std::sin(t * 4.8f));
  s.Shape({{-12, -4}, {0, -1}, {12, -4}, {12, 0.5f}, {0, 3.5f}, {-12, 0.5f}}, 0xE2283A);
  s.ShapeAt({{0, 0}, {6, 0}, {8, 14}, {1, 14}}, 6, 0, 1, 0.12f * std::sin(t * 3), 1, 0xE2283A);
  s.ShapeAt({{0.7f, 8}, {7, 8}, {7.4f, 10.4f}, {1, 10.4f}}, 6, 0, 1, 0.12f * std::sin(t * 3), 1, 0xFFFFFF);
  Stick(s, -20, -10, 42, 0.16f, -1);
  for (int i = 0; i < 26; ++i) {
    const ImVec2 p = s.Falling(i, 12, 3);
    s.Dot(p.x, p.y, 0.5f + 0.8f * Hash(i, 25), 0xFFFFFF, 0.95f, 8);
  }
  s.Finish(0x1B5C94, 0.62f, 0xFFFFFF);
}

// Angry Goose: the terror of every Canadian parking lot, honking under a storm of maple leaves.
void AngryGoose(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, beat = std::fmod(t, 1.6f), honk = beat < 0.7f ? std::sin(beat / 0.7f * 3.1416f) : 0.0f;
  s.Sky(0xF9A03F, 0xE4572E, 0x8C1C3A);
  for (int i = 0; i < 14; ++i) {  // rays from the honk
    const float a0 = 6.2832f * float(i) / 14 + t * 0.12f, L = 330;
    GradientTriangle(s.d, s.P(-22, -16), s.P(-22 + std::cos(a0) * L, -16 + std::sin(a0) * L),
                     s.P(-22 + std::cos(a0 + 0.22f) * L, -16 + std::sin(a0 + 0.22f) * L), s.C(0xFFE08A, 0.42f), s.C(0xFFE08A, 0.05f));
  }
  s.Wave(28, 1.5f, 90, 0, 0x7A8F2E, 0x3C5A1E);
  for (int i = 0; i < 14; ++i) {  // maple leaves
    const ImVec2 p = s.Falling(i, 15, 6, 430);
    s.ShapeAt({{0, -5}, {1.4f, -2.4f}, {3.6f, -3.4f}, {3.2f, -0.6f}, {5, 0.4f}, {2.4f, 2.2f}, {0.5f, 2.2f}, {0.4f, 5}, {-0.4f, 5}, {-0.5f, 2.2f},
               {-2.4f, 2.2f}, {-5, 0.4f}, {-3.2f, -0.6f}, {-3.6f, -3.4f}, {-1.4f, -2.4f}},
              p.x, p.y, 0.7f + 0.5f * Hash(i, 31), t * (0.8f + Hash(i, 32)) + float(i), 1, i % 3 ? 0xD8232F : 0xFFC23A, 0.95f);
  }
  // Legs, body, wings held up, the neck stretched at you, the open beak.
  s.Line(6, 24, 5, 34, 0x2A2A30, 1, 2.2f), s.Line(14, 24, 15, 34, 0x2A2A30, 1, 2.2f);
  s.Shape({{5, 33}, {-1, 36}, {8, 36}}, 0x2A2A30), s.Shape({{15, 33}, {9, 36}, {18, 36}}, 0x2A2A30);
  const float flap = 3 * std::sin(t * 9) * (0.3f + honk);
  s.Shape({{28, 10}, {42, 4}, {38, 14}, {30, 20}}, 0x2E2A2A);
  s.Shape({{6, 10}, {14, -16 - flap}, {30, -28 - flap}, {38, -20 - flap}, {35, -8 - flap * 0.5f}, {28, 12}}, 0x8A6A4A);
  s.Shape({{10, 8}, {17, -12 - flap}, {29, -22 - flap}, {31, -12 - flap}, {26, 8}}, 0xA98A66);
  s.Oval(13, 15, 19, 11.5f, 0x9A7A58, 1, 28);
  s.Oval(12, 20, 16, 7, 0xE9DCC6, 1, 22);
  for (int i = 0; i < 4; ++i) s.Ring(16 + float(i) * 4, 12, 4, 4, 0.3f, 2.2f, 0x6E5238, 0.9f, 1, 6);
  const float hx = -14 - 3 * honk, hy = -14 + honk;
  s.Curve({0, 14}, {-12, 8}, {2, -10}, {hx + 2, hy}, 0x1A1A20, 1, 9, 16);
  s.Oval(hx, hy, 8.6f, 7, 0x1A1A20, 1, 22);
  s.Tilted(hx + 2, hy + 3, 5, 3, -0.5f, 0xFFFFFF);
  const float open = 1 + 4.5f * honk;
  s.Tri({hx - 6, hy - 3}, {hx - 6, hy + 1}, {hx - 19, hy - open}, 0x2C2C34);
  s.Tri({hx - 6, hy + 1}, {hx - 5, hy + 4}, {hx - 17, hy + 2 + open}, 0x2C2C34);
  if (honk > 0.1f) s.Tri({hx - 6, hy - 0.5f}, {hx - 6, hy + 2.4f}, {hx - 14, hy + 1}, 0xFF5A7A);
  s.Eye(hx - 2, hy - 2, 2.5f, -1, 0.4f, 0x8A0010);
  s.Line(hx - 6.4f, hy - 5.4f, hx + 1.4f, hy - 2.8f, 0xE03030, 1, 1.6f);
  if (honk > 0.05f) {
    s.Text("HONK!", hx - 38, hy - 3, 13 + 5 * honk, 0x5A0F24, 1);
    s.Text("HONK!", hx - 39, hy - 4, 13 + 5 * honk, 0xFFFFFF, 1);
  }
  s.Finish(0x5A1020, 0.58f, 0xFFD27A);
}

// Octo Toss: an octopus who came over the glass, and found a stick for nearly every arm.
void OctoToss(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, bob = std::sin(t * 2) * 1.6f;
  s.Sky(0xE8F4FC, 0xA8CDE6);
  s.Box(-3, -37, 3, 37, 0xD0102A, 0.75f);
  s.Circle(0, 6, 46, 0x1B4FA8, 0.6f, 2.2f, 48);
  for (const float x : {-88.0f, 88.0f}) s.Box(x - 3, -37, x + 3, 37, 0x1B4FA8, 0.7f);
  for (int i = 0; i < 22; ++i) {
    const float x = s.Across(Hash(i, 41)), y = -34 + 68 * Hash(i, 42);
    s.Line(x, y, x + 8 + 10 * Hash(i, 43), y + 6 * (Hash(i, 44) - 0.5f), 0xFFFFFF, 0.8f, 0.7f);
  }
  s.Oval(0, 30, 38, 6, 0x5A7FA0, 0.45f, 28);
  // Arms: curling out from under the head, suckers along the front ones.
  for (int i = 0; i < 8; ++i) {
    const float side = i < 4 ? -1.0f : 1.0f, n = float(i % 4), wave = std::sin(t * 2.4f + float(i) * 1.3f);
    const float ex = side * (18 + n * 9), ey = 30 - n * 13 + wave * 3;
    const uint32_t col = i % 2 ? 0xC73A6E : 0xE04F82;
    if (i % 4 == 1 || i % 4 == 3) Stick(s, ex - side * 4, ey - 24, 30, side * (0.25f + 0.10f * wave), side, i == 3 ? 0x3A6FD0 : 0xC98A4B);
    s.Curve({side * (4 + n * 2), 12 + bob}, {side * (12 + n * 5), 32 - n * 2}, {side * (26 + n * 10), 34 - n * 6}, {ex, ey}, col, 1, 6.2f - n * 0.5f, 14);
    s.Dot(ex, ey, 3 - n * 0.25f, col, 1, 12);
    for (int j = 1; j < 5; ++j) {
      const float f = 0.2f * float(j), g = 1 - f;
      const float bx = g * g * g * side * (4 + n * 2) + 3 * g * g * f * side * (12 + n * 5) + 3 * g * f * f * side * (26 + n * 10) + f * f * f * ex;
      const float by = g * g * g * (12 + bob) + 3 * g * g * f * (32 - n * 2) + 3 * g * f * f * (34 - n * 6) + f * f * f * ey;
      s.Dot(bx, by + 1, 1.1f, 0xFFC2D6, 0.9f, 8);
    }
  }
  s.Oval(0, -8 + bob, 17, 19, 0xE04F82, 1, 32);
  s.Oval(0, 8 + bob, 13, 8, 0xE04F82, 1, 24);
  s.Oval(-6, -17 + bob, 5.6f, 7, 0xFF8FB2, 0.75f, 18);
  for (int i = 0; i < 4; ++i) s.Dot(6 + 5 * Hash(i, 45), -22 + 10 * Hash(i, 46) + bob, 1 + 1.2f * Hash(i, 47), 0xB02E5E, 0.8f, 10);
  s.Eye(-6, -2 + bob, 4.4f, std::sin(t), 0.3f), s.Eye(6, -2 + bob, 4.4f, std::sin(t), 0.3f);
  s.Ring(0, 5 + bob, 4.6f, 3.4f, 0.2f, 2.94f, 0x6A1238, 1, 1.4f, 10);
  // The puck it can't reach.
  const float px = 56 + 6 * std::sin(t * 1.3f);
  s.Oval(px, 25, 7, 3, 0x16161C, 1, 20), s.Oval(px, 23, 7, 3, 0x33333F, 1, 20);
  s.Finish(0x173A5E, 0.72f, 0xE04F82);
}

// Capybara Spa: the calmest animal there is, in a hot spring, an orange on its head.
void CapybaraSpa(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, y = std::sin(t * 1.0f) * 0.9f;
  s.Sky(0x1E3B4A, 0x3F7A74, 0x9CC8A0, 0.6f);
  s.Dot(62, -20, 9, 0xFFF3C8, 0.95f, 26);
  s.Bloom(62, -20, 34, 24, 0xFFF3C8, 0.35f);
  for (int i = 0; i < 12; ++i) {  // bamboo
    const float x = s.Across((float(i) + 0.5f * Hash(i, 51)) / 11), sway = std::sin(t * 0.7f + float(i)) * 1.5f;
    const uint32_t col = i % 2 ? 0x3E8A4A : 0x2D6E40;
    s.Shape({{x - 1.7f, 20}, {x + 1.7f, 20}, {x + 1.5f + sway, -38}, {x - 1.5f + sway, -38}}, col);
    for (int j = 0; j < 4; ++j) s.Line(x - 1.8f + sway * 0.25f * float(j), 14 - 14 * float(j), x + 1.8f + sway * 0.25f * float(j), 14 - 14 * float(j), 0x8FCB7A, 0.8f, 0.9f);
    s.ShapeAt({{0, 0}, {9, -2}, {13, 2}, {7, 2}}, x + sway * 0.6f, -20 + 20 * Hash(i, 52), 1, 0.3f, i % 2 ? 1.0f : -1.0f, 0x5FAE5A);
  }
  for (int i = 0; i < 16; ++i) {  // the rocks round the pool
    const float x = s.Across((float(i) + 0.3f) / 15), r = 6 + 5 * Hash(i, 53);
    s.Oval(x, 15 + 2 * Hash(i, 54), r, r * 0.62f, i % 2 ? 0x5C6470 : 0x707A86, 1, 14);
    s.Oval(x - r * 0.2f, 13 + 2 * Hash(i, 54), r * 0.5f, r * 0.2f, 0x9AA5B0, 0.7f, 10);
  }
  s.Floor(18, 0x6FD0CE, 0x2E8A98);
  // The capybara: back, big square head, small ears, sleepy eyes, the orange.
  s.Oval(17, 15 + y, 24, 15, 0x8A5F3A, 1, 28);
  s.Oval(15, 9 + y, 18, 7, 0xA5774B, 0.7f, 20);
  s.Shape({{-24, 0 + y}, {-20, -9 + y}, {-6, -14 + y}, {6, -11 + y}, {11, 0 + y}, {9, 14 + y}, {-4, 19 + y}, {-20, 17 + y}, {-25, 9 + y}}, 0xA5774B);
  s.Shape({{-24, 0 + y}, {-19, -4 + y}, {-12, 0 + y}, {-10, 12 + y}, {-20, 17 + y}, {-25, 9 + y}}, 0x7A5130);
  s.Oval(-20, 1.5f + y, 1.6f, 1, 0x2E1C10, 1, 8), s.Oval(-15, 1.6f + y, 1.6f, 1, 0x2E1C10, 1, 8);
  s.Ring(-16, 9 + y, 4, 2, 0.2f, 2.6f, 0x2E1C10, 1, 1, 8);
  s.Oval(4, -13 + y, 4, 3.6f, 0x7A5130, 1, 12), s.Oval(-8, -14 + y, 3.4f, 3, 0x7A5130, 1, 12);
  s.Ring(-4, -3 + y, 3.4f, 1.8f, 0.1f, 3.04f, 0x2E1C10, 1, 1.4f, 8);
  s.Oval(3, 5 + y, 3, 1.8f, 0xE88A7A, 0.6f, 10);
  s.Dot(-2, -20 + y, 6.4f, 0xFF9A2E, 1, 20), s.Dot(-4, -22 + y, 2.2f, 0xFFC87A, 0.8f, 10);
  s.Oval(1, -26.6f + y, 3.4f, 1.5f, 0x4FA84A, 1, 10);
  s.Wave(20, 0.8f, 40, 4, 0x8FE4DE, 0x2E8A98, 0.72f);
  for (int i = 0; i < 3; ++i) {
    const float f = std::fmod(t * 0.4f + float(i) / 3, 1.0f);
    s.Ring(4, 22, 28 + 26 * f, 4 + 4 * f, 0, 6.2832f, 0xE8FFFB, 0.6f * (1 - f), 0.8f, 28);
  }
  for (int i = 0; i < 2; ++i) s.Oval(46 + 18 * float(i), 27 + std::sin(t + float(i)), 4, 3.4f, 0xFF9A2E, 1, 14);
  for (int i = 0; i < 9; ++i) {  // steam
    const float f = std::fmod(t * 0.22f + Hash(i, 55), 1.0f), x = s.Across(Hash(i, 56)) + 4 * std::sin(t + float(i));
    s.Bloom(x, 22 - 52 * f, 9 + 9 * f, 6 + 7 * f, 0xFFFFFF, 0.34f * std::sin(f * 3.1416f));
  }
  s.Finish(0x12303A, 0.55f, 0xBFEBD8);
}

// Dino Skate: sixty-five million years of waiting for ice time, and arms too short for the stick.
void DinoSkate(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, stride = std::sin(t * 4), y = std::fabs(stride) * -1.4f;
  s.Sky(0x5B2A86, 0xE8604A, 0xFFC76A, 0.6f);
  s.Shape({{40, 16}, {60, -14}, {69, -14}, {92, 16}}, 0x4A2440);  // the volcano
  s.Shape({{58, -11}, {60, -14}, {69, -14}, {72, -10}, {68, -4}, {65, -9}, {62, 0}}, 0xFF7A1E);
  s.Bloom(64, -20, 24, 18, 0xFF8A2E, 0.6f + 0.2f * std::sin(t * 5));
  for (int i = 0; i < 12; ++i) {
    const float f = std::fmod(t * 0.55f + Hash(i, 61), 1.0f), v = (Hash(i, 62) - 0.5f) * 46;
    s.Dot(64 + v * f, -15 - 38 * f + 52 * f * f, 1.6f * (1 - 0.5f * f), i % 2 ? 0xFFD24A : 0xFF5A1E, 1 - f * 0.5f, 8);
  }
  for (int i = 0; i < 7; ++i) {  // ferns
    const float x = s.Across(float(i) / 6) + 8;
    for (int j = 0; j < 5; ++j) {
      const float an = 3.1416f * (1.08f + 0.21f * float(j));
      s.ShapeAt({{0, -1}, {8, -2.4f}, {15, 1.6f}, {8, 0.8f}}, x, 17, 0.9f, an + 0.04f * std::sin(t + float(j)), 1, j % 2 ? 0x23543C : 0x2E6A48);
    }
  }
  s.Floor(16, 0xDDF3FF, 0x8FC3E6);
  for (int i = 0; i < 5; ++i) {
    const float x = s.Right() - std::fmod(t * 40 + 55 * float(i), s.Right() - s.Left());
    s.Line(x, 22 + 3 * float(i), x + 24, 22 + 3 * float(i), 0xFFFFFF, 0.8f, 0.8f);
  }
  s.Oval(3, 34, 26, 2.6f, 0x4A7AA0, 0.45f, 24);
  // Tail, legs on skates, body, belly, plates, tiny arms and the stick, the head.
  const uint32_t green = 0x57B04A, dark = 0x3A8238, belly = 0xDDF0A0;
  s.Shape({{8, 2 + y}, {24, 6 + y}, {44, -6 + y + 3 * stride}, {28, 16 + y}, {10, 18 + y}}, green);
  for (const float side : {1.0f, -1.0f}) {
    const float fx = 6 + side * (6 + 4 * stride * side), fy = 29 - (side * stride > 0 ? 2.5f : 0);
    s.Shape({{3, 8 + y}, {15, 9 + y}, {fx + 5, fy}, {fx - 4, fy}}, side > 0 ? dark : green);
    s.Shape({{fx - 9, fy - 2}, {fx + 5, fy - 3}, {fx + 5, fy + 2.4f}, {fx - 9, fy + 2.4f}}, 0x24242E);
    s.Line(fx - 11, fy + 4.4f, fx + 6, fy + 4.4f, 0xE8F0F8, 1, 1.3f);
  }
  s.Oval(4, 5 + y, 14, 16, green, 1, 28);
  s.Oval(-1, 8 + y, 9, 12, belly, 1, 22);
  for (int i = 0; i < 4; ++i) {
    const float px = 10 + float(i) * 6, py = -13 + float(i) * 6 + y;
    s.Tri({px - 3, py + 4}, {px + 5, py + 6}, {px + 5, py - 4}, 0xFF9A3A);
  }
  Stick(s, -4, -2 + y, 33, 0.52f + 0.05f * stride, -1);
  s.Curve({-6, 2 + y}, {-11, 4 + y}, {-12, 7 + y}, {-9, 9 + y}, dark, 1, 3.2f, 8);
  s.Shape({{8, -10 + y}, {8, -26 + y}, {-2, -34 + y}, {-16, -32 + y}, {-27, -25 + y}, {-28, -18 + y}, {-14, -16 + y}, {-8, -4 + y}}, green);
  s.Shape({{-26, -15.4f + y}, {-12, -15 + y}, {-6, -6 + y}, {-20, -9.4f + y}}, dark);
  for (int i = 0; i < 5; ++i) s.Tri({-26 + 3.3f * float(i), -18 + y}, {-23.4f + 3.3f * float(i), -18 + y}, {-24.8f + 3.3f * float(i), -14.6f + y}, 0xFFFFFF);
  s.Dot(-25, -23.4f + y, 0.9f, 0x1E4A20, 1, 8);
  s.Eye(-10, -26 + y, 3.4f, -1, 0.3f);
  s.Shape({{8, -26 + y}, {8, -33 + y}, {-2, -38 + y}, {-13, -36 + y}, {-16, -31 + y}}, 0xD8232F);  // a helmet
  s.Line(-15, -31.6f + y, 8, -26.6f + y, 0x8A1020, 1, 1.2f);
  s.Finish(0x3A1650, 0.58f, 0xFFC76A);
}

// Jellyfish Drift: glowing bells pulsing up out of the dark.
void JellyfishDrift(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x08134A, 0x0A2A6E, 0x02061E, 0.35f);
  s.Bloom(0, -10, 90, 50, 0x2F6BFF, 0.30f);
  for (int i = 0; i < 40; ++i) {  // plankton
    const ImVec2 p = s.Falling(i, 4, 4, 440);
    s.Dot(p.x, -p.y, 0.4f + 0.6f * Hash(i, 71), 0x9AF0FF, 0.35f + 0.35f * std::sin(t * 2 + float(i)), 6);
  }
  constexpr struct { float x, y, k; uint32_t rgb; } kJellies[] = {
      {62, -8, 0.62f, 0x6FE8FF}, {-52, 6, 0.55f, 0xB48CFF}, {96, 12, 0.4f, 0xFF9ACB}, {34, 20, 0.36f, 0x8CFFD8}, {-88, -12, 0.42f, 0x6FE8FF}, {0, -9, 1.25f, 0xFF7AC8}};
  for (int n = 0; n < 6; ++n) {
    const auto& j = kJellies[n];
    const float beat = std::sin(t * 2.2f + float(n) * 1.7f), x = j.x + 3 * std::sin(t * 0.6f + float(n)), y = j.y + 3.5f * std::sin(t * 1.1f + float(n) - 0.8f);
    const float w = j.k * (16 - 2.2f * beat), h = j.k * (15 + 2 * beat);
    s.Bloom(x, y, 34 * j.k, 30 * j.k, j.rgb, 0.45f);
    for (int k = 0; k < 7; ++k) {  // tentacles
      const float f = float(k) / 6 * 2 - 1, len = j.k * (20 + 10 * Hash(k + n * 9, 72));
      ImVec2 pts[9];
      for (int q = 0; q < 9; ++q) {
        const float g = float(q) / 8;
        pts[q] = s.P(x + f * w * 0.75f + j.k * 3.4f * g * std::sin(t * 2.6f - g * 5 + float(k) * 0.8f), y + g * len);
      }
      s.d->AddPolyline(pts, 9, s.C(Mix(j.rgb, 0xFFFFFF, 0.35f), k % 2 ? 0.55f : 0.85f), 0, (k % 2 ? 0.8f : 1.5f) * j.k * s.u);
    }
    ImVec2 bell[20];  // the bell: a dome, a scalloped hem
    for (int q = 0; q < 12; ++q) {
      const float an = 3.1416f + 3.1416f * float(q) / 11;
      bell[q] = s.P(x + std::cos(an) * w, y + std::sin(an) * h);
    }
    for (int q = 0; q < 8; ++q) bell[12 + q] = s.P(x + w * (1 - 2 * (float(q) + 0.5f) / 8), y + j.k * (q % 2 ? 0.4f : 3.2f));
    FillShape(s.d, bell, 20, s.C(j.rgb, 0.72f));
    s.Oval(x, y - h * 0.38f, w * 0.62f, h * 0.42f, 0xFFFFFF, 0.28f, 20);
    for (int q = -1; q <= 1; ++q) s.Oval(x + float(q) * w * 0.4f, y - h * 0.38f, w * 0.13f, h * 0.2f, 0xFFFFFF, 0.6f, 10);
    s.Ring(x, y, w * 0.86f, h * 0.86f, 3.6f, 4.5f, 0xFFFFFF, 0.8f, 1.4f * j.k, 8);
  }
  s.Finish(0x02061E, 0.5f, 0xFF9AD8);
}

namespace {
void Crab(const Scene& s, float x, float y, float k, float beat, uint32_t rgb) {
  const uint32_t dark = Mix(rgb, 0x000000, 0.28f), light = Mix(rgb, 0xFFFFFF, 0.35f);
  for (const float side : {-1.0f, 1.0f}) {
    for (int i = 0; i < 3; ++i) {
      const float lx = x + side * (11 + 3 * float(i)) * k, up = std::sin(beat * 6.2832f + float(i)) * 1.2f * k;
      s.Line(x + side * 9 * k, y - 4 * k, lx + side * 3 * k, y - (4 - float(i)) * k + up, dark, 1, 1.9f * k);
      s.Line(lx + side * 3 * k, y - (4 - float(i)) * k + up, lx + side * 5 * k, y + 3 * k, dark, 1, 1.6f * k);
    }
    // The arm up, the claw snapping on the beat.
    const float cy = y - (23 + 4 * std::fabs(std::sin(beat * 3.1416f + (side > 0 ? 1.57f : 0)))) * k, cx = x + side * 17 * k;
    s.Curve({x + side * 10 * k, y - 8 * k}, {x + side * 19 * k, y - 8 * k}, {x + side * 19 * k, y - 15 * k}, {cx, cy + 4 * k}, dark, 1, 3 * k, 8);
    const float snap = 0.25f + 0.25f * std::sin(beat * 12.566f);
    s.ShapeAt({{-5, 3}, {-6.5f, -5}, {-2, -10}, {-1.4f, -4}, {1, 0}, {0, 5}}, cx, cy, k, -snap, side, rgb);
    s.ShapeAt({{5, 3}, {6, -4}, {2.4f, -9}, {1.4f, -3}, {-1, 0}, {0, 5}}, cx, cy, k, snap, side, light);
    s.Line(x + side * 4 * k, y - 13 * k, x + side * 5 * k, y - 19 * k, dark, 1, 1.4f * k);
    s.Eye(x + side * 5 * k, y - 20 * k, 2.7f * k, side * 0.4f, 0);
  }
  s.Oval(x, y - 7 * k, 14 * k, 8.6f * k, rgb, 1, 26);
  s.Oval(x - 3 * k, y - 11 * k, 7 * k, 2.6f * k, light, 0.7f, 14);
  s.Ring(x, y - 6 * k, 4.5f * k, 3.4f * k, 0.2f, 2.94f, 0x4A0A14, 1, 1.4f * k, 8);
}
}  // namespace

// Crab Rave: lasers over the beach, everybody's claws up.
void CrabRave(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, beat = t * 2.1f, hit = std::pow(1 - std::fmod(beat, 1.0f), 3.0f);
  s.Sky(0x140A3C, 0x5A1688, 0xFF5F8A, 0.62f);
  s.Stars(26, -4);
  s.Dot(0, 12, 26, 0xFFD24A, 1, 40);
  s.Bloom(0, 8, 60 + 14 * hit, 40 + 8 * hit, 0xFF9A4A, 0.5f);
  constexpr uint32_t kLasers[] = {0x4AFFD0, 0xFF4AD8, 0xFFF04A, 0x4AA8FF};
  for (int i = 0; i < 10; ++i) {
    const float x = i % 2 ? s.Across(0.06f) : s.Across(0.94f), an = (i % 2 ? -0.5f : -2.64f) + 0.55f * std::sin(t * (0.7f + 0.13f * float(i)) + float(i));
    GradientTriangle(s.d, s.P(x, 24), s.P(x + std::cos(an - 0.02f) * 220, 24 + std::sin(an - 0.02f) * 220),
                     s.P(x + std::cos(an + 0.02f) * 220, 24 + std::sin(an + 0.02f) * 220), s.C(kLasers[i % 4], 0.95f), s.C(kLasers[i % 4], 0.12f));
  }
  s.Floor(12, 0x2FA8C8, 0x1C5FA0, 1, 22);
  for (int i = 0; i < 9; ++i) s.Line(-16 + 3 * std::sin(float(i) * 2 + t), 13 + float(i), 16 + 3 * std::sin(float(i) * 3 - t), 13 + float(i), 0xFFE08A, 0.7f, 0.7f);
  s.Wave(21, 1.6f, 70, 0, 0xF6D08A, 0xC98A4A);
  for (const float side : {-1.0f, 1.0f}) {  // speakers, thumping
    const float x = side * 72;
    s.Box(x - 11, -8, x + 11, 26, 0x16121E, 1, 1.5f);
    s.Frame(x - 11, -8, x + 11, 26, 0x5A4A7A, 1, 1, 1.5f);
    for (const float y : {1.0f, 16.0f}) {
      s.Dot(x, y, (6.6f + 0.9f * hit) * (y > 10 ? 1.1f : 0.85f), 0x3A3250, 1, 22);
      s.Dot(x, y, (3.4f + 1.4f * hit) * (y > 10 ? 1.1f : 0.85f), 0x8A7AB8, 1, 16);
    }
  }
  const float hop = -3.4f * std::fabs(std::sin(beat * 3.1416f)), step = 3 * std::sin(beat * 1.5708f);
  Crab(s, -39 + step, 27 + hop * 0.7f, 0.62f, beat + 0.5f, 0xFF9A3A);
  Crab(s, 39 + step, 27 + hop * 0.7f, 0.62f, beat + 0.5f, 0xFF6FA8);
  Crab(s, step, 32 + hop, 1.2f, beat, 0xF03A34);
  s.Finish(0x1C0A3C, 0.55f, 0xFF7AC8);
}

// Koi Pond: seen from above, two big koi circling each other under lily pads.
void KoiPond(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x0E4A52, 0x146A68, 0x0A3A48);
  for (int i = 0; i < 26; ++i) s.Oval(s.Across(Hash(i, 81)), -36 + 72 * Hash(i, 82), 4 + 6 * Hash(i, 83), 3 + 3 * Hash(i, 84), i % 2 ? 0x0B3E48 : 0x1D7A74, 0.5f, 12);
  const auto koi = [&](float cx, float cy, float rx, float ry, float an, float k, uint32_t base, uint32_t spot) {
    // The spine follows the circle it swims, waving; the body is discs along it.
    ImVec2 p[12];
    for (int i = 0; i < 12; ++i) {
      const float b = an - 0.085f * float(i) * k * 24 / std::max(rx, ry), wob = 0.5f * std::sin(t * 5 - float(i) * 0.7f) * float(i) * 0.22f;
      p[i] = ImVec2(cx + std::cos(b) * (rx + wob), cy + std::sin(b) * (ry + wob));
    }
    for (int i = 0; i < 9; ++i) s.Dot(p[i].x + 2.5f, p[i].y + 4, k * (6.4f - 0.5f * float(i)), 0x04242C, 0.32f, 12);
    const float dx = p[10].x - p[8].x, dy = p[10].y - p[8].y, len = std::max(std::hypot(dx, dy), 0.01f), ux = dx / len, uy = dy / len;
    const float flick = 0.5f * std::sin(t * 5 - 6);
    s.Tri(p[8], {p[9].x + (ux * 13 - uy * (7 + 4 * flick)) * k, p[9].y + (uy * 13 + ux * (7 + 4 * flick)) * k},
          {p[9].x + (ux * 8) * k, p[9].y + (uy * 8) * k}, Mix(base, spot, 0.5f), 0.85f);
    s.Tri(p[8], {p[9].x + (ux * 13 + uy * (7 - 4 * flick)) * k, p[9].y + (uy * 13 - ux * (7 - 4 * flick)) * k},
          {p[9].x + (ux * 8) * k, p[9].y + (uy * 8) * k}, Mix(base, spot, 0.35f), 0.85f);
    const float hx = p[0].x - p[2].x, hy = p[0].y - p[2].y, hl = std::max(std::hypot(hx, hy), 0.01f), fx = hx / hl, fy = hy / hl;
    for (const float side : {-1.0f, 1.0f})
      s.Tri({p[2].x, p[2].y}, {p[3].x + side * -fy * 12 * k, p[3].y + side * fx * 12 * k}, {p[4].x + side * -fy * 5 * k, p[4].y + side * fx * 5 * k}, base, 0.75f);
    constexpr float kWide[] = {4.2f, 5.8f, 6.5f, 6.6f, 6.2f, 5.4f, 4.4f, 3.4f, 2.4f, 1.6f};
    for (int i = 9; i >= 0; --i) s.Dot(p[i].x, p[i].y, k * kWide[i], base, 1, 16);
    for (const int i : {0, 3, 4, 7}) s.Dot(p[i].x + 1.2f * k, p[i].y - 0.6f * k, k * kWide[i] * 0.72f, spot, 1, 12);
    for (const float side : {-1.0f, 1.0f}) s.Dot(p[0].x + (fx * 1.4f - side * fy * 3) * k, p[0].y + (fy * 1.4f + side * fx * 3) * k, 0.9f * k, 0x101018, 1, 8);
  };
  koi(0, 0, 25, 21, t * 0.75f, 1.0f, 0xFFF6EA, 0xF0481E);
  koi(0, 0, 25, 21, t * 0.75f + 3.1416f, 1.0f, 0xFFA02E, 0xFFE9C8);
  koi(66, 2, 20, 18, -t * 0.6f, 0.62f, 0x2A2A34, 0xF0481E);
  koi(-70, 6, 20, 16, t * 0.6f + 2, 0.6f, 0xFFD85A, 0xFFFFFF);
  for (int i = 0; i < 7; ++i) {  // lily pads, a flower on some
    constexpr float kX[] = {-34, 37, 92, -56, 58, -98, 118}, kY[] = {-27, 26, -22, 29, -30, -18, 20};
    const float x = kX[i] + std::sin(t * 0.5f + float(i)), y = kY[i], r = 8 + 5 * Hash(i, 85), a0 = 6.28f * Hash(i, 86);
    s.Dot(x + 1.5f, y + 2.5f, r, 0x04242C, 0.35f, 20);
    s.d->PathLineTo(s.P(x, y));
    s.d->PathArcTo(s.P(x, y), r * s.u, a0, a0 + 5.7f, 20);
    s.d->PathFillConcave(s.C(i % 2 ? 0x3FA04E : 0x57B85A));
    for (int k = 0; k < 5; ++k) s.Line(x, y, x + std::cos(a0 + 0.6f + 1.1f * float(k)) * r * 0.85f, y + std::sin(a0 + 0.6f + 1.1f * float(k)) * r * 0.85f, 0x2A7A3C, 0.7f, 0.6f);
    if (i % 2 == 0)
      for (int k = 0; k < 8; ++k) s.Tilted(x + std::cos(0.785f * float(k)) * 3, y + std::sin(0.785f * float(k)) * 3, 3, 1.4f, 0.785f * float(k), k % 2 ? 0xFFB3D0 : 0xFFE3EE, 1, 8);
    if (i % 2 == 0) s.Dot(x, y, 1.5f, 0xFFD24A, 1, 8);
  }
  for (int i = 0; i < 5; ++i) {  // rain rings
    const float f = std::fmod(t * 0.5f + Hash(i, 87), 1.0f);
    const int n = int(t * 0.5f + Hash(i, 87)) * 5 + i;
    s.Ring(s.Across(Hash(n, 88)), -30 + 60 * Hash(n, 89), 14 * f, 12 * f, 0, 6.2832f, 0xD8FFF6, 0.6f * (1 - f), 0.7f, 20);
  }
  s.Finish(0x06303A, 0.55f, 0xFFB38A);
}

// Trash Panda: a raccoon up from the bins at 2 a.m. with your slice of pizza.
void TrashPanda(const Canvas& c) {
  const Scene s(c);
  const float t = s.t, peek = 2 * std::sin(t * 1.6f);
  s.Sky(0x10182E, 0x24304E);
  for (int row = 0; row < 8; ++row)  // bricks
    for (int i = 0; i < 24; ++i) {
      const float x = s.Left() + float(i) * 20 + (row % 2 ? 10.0f : 0.0f), y = -37 + float(row) * 8;
      if (x < s.Right()) s.Box(x + 0.6f, y + 0.6f, x + 19.4f, y + 7.4f, Mix(0x3A2F4A, 0x53405A, Hash(i * 9 + row, 91)), 0.8f);
    }
  // A street lamp's cone.
  GradientTriangle(s.d, s.P(56, -40), s.P(10, 40), s.P(110, 40), s.C(0xFFE39A, 0.55f), s.C(0xFFE39A, 0.12f));
  s.Bloom(56, -36, 20, 14, 0xFFF0B8, 0.9f);
  s.Floor(28, 0x2A2F40, 0x171B28);
  for (int i = 0; i < 3; ++i) {  // bags
    const float x = 40 + 17 * float(i);
    s.Oval(x, 27, 11, 9 - float(i), i % 2 ? 0x1C1F2C : 0x262A3A, 1, 18);
    s.Tri({x - 3, 19}, {x + 3, 19}, {x, 13 + float(i)}, 0x262A3A);
    s.Oval(x - 4, 22, 2, 4, 0x4A5068, 0.7f, 8);
  }
  // The raccoon: tail behind, ears, mask, paws on the rim, the slice.
  const float y = -10 + peek;
  for (int i = 0; i < 6; ++i) {
    const float f = float(i) / 5;
    s.Dot(22 + 12 * f, 6 - 22 * f + 2 * std::sin(t * 2 + f * 3), 5.4f - 0.5f * float(i), i % 2 ? 0x2A2A34 : 0x8E939E, 1, 14);
  }
  s.Oval(0, y + 16, 15, 14, 0x7E848F, 1, 24);
  for (const float side : {-1.0f, 1.0f}) {
    s.Dot(side * 13, y - 12, 6, 0x6A707C, 1, 16), s.Dot(side * 13, y - 12, 3.4f, 0xE8C8C8, 1, 12);
  }
  s.Oval(0, y, 19, 15, 0x8E939E, 1, 28);
  s.Shape({{-20, y + 2}, {-13, y - 7}, {-2, y - 3}, {-3, y + 5}, {-13, y + 8}}, 0x23232C);
  s.Shape({{20, y + 2}, {13, y - 7}, {2, y - 3}, {3, y + 5}, {13, y + 8}}, 0x23232C);
  s.Shape({{-15, y - 7.6f}, {-6, y - 9}, {-2, y - 3.4f}, {-12, y - 6}}, 0xF2F4F8), s.Shape({{15, y - 7.6f}, {6, y - 9}, {2, y - 3.4f}, {12, y - 6}}, 0xF2F4F8);
  s.Oval(0, y + 8, 7.4f, 5.4f, 0xF2F4F8, 1, 18);
  s.Oval(0, y + 5.4f, 2.6f, 1.9f, 0x16161C, 1, 12);
  s.Ring(0, y + 9, 3, 2, 0.2f, 2.94f, 0x3A3A44, 1, 0.9f, 8);
  s.Bloom(-9, y, 7, 6, 0xFFF6A0, 0.5f), s.Bloom(9, y, 7, 6, 0xFFF6A0, 0.5f);
  s.Eye(-9, y, 3.5f, std::sin(t * 1.3f), 0.1f), s.Eye(9, y, 3.5f, std::sin(t * 1.3f), 0.1f);
  // The can, ribbed, its lid tipped.
  s.d->AddRectFilledMultiColor(s.P(-22, 13), s.P(22, 40), s.C(0xA8B0BC), s.C(0x5E6674), s.C(0x4A515E), s.C(0x8A929E));
  for (int i = -3; i <= 3; ++i) s.Box(float(i) * 6 - 0.8f, 17, float(i) * 6 + 0.8f, 40, 0x434A56, 0.7f);
  s.Box(-24, 11, 24, 16, 0xC8D0DA, 1, 1.5f), s.Box(-24, 14, 24, 16, 0x7E8794, 1, 1);
  s.ShapeAt({{-24, 0}, {-18, -5}, {18, -5}, {24, 0}}, -40, 22, 0.95f, -1.15f, 1, 0x98A1AE);
  s.Oval(-13, 11, 4.4f, 3, 0x4A4E58, 1, 12);
  const float px = 17, py = 5 + peek * 0.5f;
  s.ShapeAt({{-7, -9}, {8, -6}, {-2, 12}}, px, py, 1, 0.25f, 1, 0xFFD45A);
  s.ShapeAt({{-8.4f, -11.4f}, {9.4f, -8}, {8, -5}, {-8, -8}}, px, py, 1, 0.25f, 1, 0xC98238);
  s.Dot(px - 2, py - 3, 2, 0xD8372A, 1, 10), s.Dot(px + 3, py - 2, 1.8f, 0xD8372A, 1, 10), s.Dot(px - 1.4f, py + 3.4f, 1.6f, 0xD8372A, 1, 10);
  s.Oval(15, 11, 4.4f, 3, 0x4A4E58, 1, 12);
  for (int i = 0; i < 3; ++i) {  // flies
    const float an = t * (2.4f + float(i)) + 2 * float(i);
    s.Dot(46 + 18 * std::cos(an), 6 + 8 * std::sin(an * 1.7f), 0.8f, 0x0A0A10, 1, 6);
  }
  s.Finish(0x10182E, 0.55f, 0xFFE39A);
}

// Yeti Sighting: caught on film at last, and it waved.
void YetiSighting(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x33507E, 0x86A8D0, 0xDCEAF8, 0.7f);
  s.Shape({{-150, 20}, {-96, -22}, {-60, 6}, {-22, -30}, {24, 4}, {64, -27}, {104, 2}, {140, -18}, {190, 20}}, 0x6E8CB8, 0.9f);
  s.Tri({-22, -30}, {-34, -18.5f}, {-8, -19}, 0xF4FAFF), s.Tri({64, -27}, {52, -17.5f}, {77, -17.5f}, 0xF4FAFF);
  const auto spruce = [&](float x, float base, float h, uint32_t rgb) {
    for (int k = 0; k < 4; ++k) {
      const float top = base - h + float(k) * h * 0.2f, w = h * (0.13f + 0.065f * float(k));
      s.Tri({x, top}, {x + w, top + h * 0.34f}, {x - w, top + h * 0.34f}, rgb);
      s.Tri({x, top}, {x + w * 0.5f, top + h * 0.17f}, {x - w * 0.5f, top + h * 0.17f}, 0xEAF4FF, 0.9f);
    }
  };
  for (int i = 0; i < 14; ++i) spruce(s.Across((float(i) + 0.6f * Hash(i, 101)) / 13), 20, 22 + 14 * Hash(i, 102), 0x2E5470);
  s.Wave(18, 2, 120, 0, 0xFFFFFF, 0xBCD4EC);
  // The yeti: shaggy edge first, then the body, the blue face, one arm waving.
  const float y = 2 + std::sin(t * 1.7f) * 0.8f, wave = 0.35f * std::sin(t * 6);
  const auto shag = [&](float x, float yy, float rx, float ry, uint32_t rgb) {
    ImVec2 pts[36];
    for (int i = 0; i < 36; ++i) {
      const float an = 6.2832f * float(i) / 36, k = i % 2 ? 1.0f : 1.13f;
      pts[i] = s.P(x + std::cos(an) * rx * k, yy + std::sin(an) * ry * k);
    }
    FillShape(s.d, pts, 36, s.C(rgb));
  };
  s.Oval(0, 34, 26, 3, 0x7E9CC0, 0.6f, 22);
  shag(-9, 30, 8, 6, 0xD8E6F4), shag(9, 30, 8, 6, 0xD8E6F4);
  s.ShapeAt({{-5, 0}, {5, 0}, {6, -24}, {-1, -28}, {-6, -22}}, 17, 4 + y, 1, 0.55f + wave, 1, 0xEAF3FB);
  const float ax = 17 + std::sin(0.55f + wave) * 27, ay = 4 + y - std::cos(0.55f + wave) * 27;
  s.Dot(ax, ay, 5, 0x6FA0D8, 1, 14);
  for (int i = -1; i <= 1; ++i) s.Dot(ax + 4 * std::sin(0.55f + wave + 0.6f * float(i)), ay - 5 * std::cos(0.55f + wave + 0.6f * float(i)), 1.8f, 0x6FA0D8, 1, 8);
  shag(0, 13 + y, 19, 19, 0xF4F9FF);
  shag(-18, 14 + y, 6, 13, 0xDCE9F6);
  shag(0, -13 + y, 15, 14, 0xF4F9FF);
  s.Oval(0, -11 + y, 10.5f, 9.4f, 0x7FAEE0, 1, 24);
  s.Eye(-4.2f, -14 + y, 3, 0, 0), s.Eye(4.2f, -14 + y, 3, 0, 0);
  s.Shape({{-5.4f, -8.4f + y}, {5.4f, -8.4f + y}, {3, -4 + y}, {-3, -4 + y}}, 0x26406A);
  s.Tri({-4, -8.4f + y}, {-1.8f, -8.4f + y}, {-2.9f, -5.8f + y}, 0xFFFFFF), s.Tri({4, -8.4f + y}, {1.8f, -8.4f + y}, {2.9f, -5.8f + y}, 0xFFFFFF);
  for (const float side : {-1.0f, 1.0f}) s.Shape({{side * 9, -23 + y}, {side * 15, -31 + y}, {side * 13.4f, -20 + y}}, 0xC8B08A);
  spruce(-50, 38, 50, 0x1C3E58), spruce(58, 38, 46, 0x1C3E58);
  // The camera's view: corners and a red dot.
  for (const float sx : {-1.0f, 1.0f})
    for (const float sy : {-1.0f, 1.0f}) {
      s.Line(sx * 34, sy * 32, sx * 26, sy * 32, 0xFFFFFF, 0.9f, 1);
      s.Line(sx * 34, sy * 32, sx * 34, sy * 24, 0xFFFFFF, 0.9f, 1);
    }
  if (std::fmod(t, 1.0f) < 0.6f) s.Dot(-30, -28, 1.7f, 0xFF2A2A, 1, 12);
  s.Text("REC", -23.4f, -28, 6, 0xFFFFFF, 0.95f);
  for (int i = 0; i < 26; ++i) {
    const ImVec2 p = s.Falling(i, 16, 5);
    s.Dot(p.x, p.y, 0.5f + 1.1f * Hash(i, 103), 0xFFFFFF, 0.95f, 8);
  }
  s.Finish(0x23406A, 0.62f, 0xFFFFFF);
}

namespace {
void PizzaSlice(const Scene& s, float x, float y, float k, float turn, int seed) {
  s.ShapeAt({{-13, -12}, {-6, -14.6f}, {0, -15.4f}, {6, -14.6f}, {13, -12}, {0, 20}}, x, y, k, turn, 1, 0xFFC944);
  s.ShapeAt({{-15, -13}, {-7, -17.4f}, {0, -18.6f}, {7, -17.4f}, {15, -13}, {13, -9.6f}, {6, -13}, {0, -14}, {-6, -13}, {-13, -9.6f}}, x, y, k, turn, 1, 0xC97B34);
  s.ShapeAt({{-13, -14}, {-7, -17}, {0, -18}, {7, -17}, {6, -16}, {0, -16.8f}, {-6, -16}}, x, y, k, turn, 1, 0xEBAE62);
  const float cs = std::cos(turn), sn = std::sin(turn);
  const auto spot = [&](float px, float py, float r, uint32_t rgb) { s.Dot(x + (px * cs - py * sn) * k, y + (px * sn + py * cs) * k, r * k, rgb, 1, 14); };
  constexpr float kSpots[][2] = {{-5.5f, -7}, {5.4f, -6}, {-1, 1}, {1, 10.5f}};
  for (int i = 0; i < 4; ++i) {
    spot(kSpots[i][0], kSpots[i][1], i == 3 ? 2.1f : 3.3f, 0xB8281E);
    spot(kSpots[i][0] - 0.4f, kSpots[i][1] - 0.4f, i == 3 ? 1.6f : 2.7f, 0xE0483A);
  }
  if (seed % 2 == 0) spot(0.4f, -9.4f, 1.1f, 0x3E9A48), spot(4, 2.6f, 1, 0x3E9A48), spot(-4.4f, -1.6f, 0.9f, 0x3E9A48);
}
}  // namespace

// Pizza Party: a slice with the cheese still running, more of them raining past a diner's checks.
void PizzaParty(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0xE8412E, 0xB01E2A);
  for (int row = 0; row < 2; ++row)
    for (int i = 0; i < 66; ++i) {
      const float x = s.Left() + float(i) * 7;
      if (x < s.Right() && (i + row) % 2) s.Box(x, 23 + 7 * float(row), x + 7, 30 + 7 * float(row), 0xFFF4E0);
    }
  for (int i = 0; i < 12; ++i) {
    const float a0 = 6.2832f * float(i) / 12 + t * 0.2f;
    GradientTriangle(s.d, s.P(0, 0), s.P(std::cos(a0) * 330, std::sin(a0) * 330), s.P(std::cos(a0 + 0.26f) * 330, std::sin(a0 + 0.26f) * 330),
                     s.C(0xFFB03A, 0.55f), s.C(0xFFB03A, 0.05f));
  }
  for (int i = 0; i < 11; ++i) {
    const ImVec2 p = s.Falling(i, 17, 4, 450);
    if (std::fabs(p.x) < 21) continue;  // behind the big one: skip, it hides them
    PizzaSlice(s, p.x, p.y, 0.36f + 0.22f * Hash(i, 111), t * (0.5f + Hash(i, 112)) * (i % 2 ? 1.0f : -1.0f) + float(i), i);
  }
  s.Bloom(0, 0, 44, 40, 0xFFE08A, 0.55f);
  // Cheese running off the big slice, then the slice.
  const float turn = 0.10f * std::sin(t * 1.4f);
  for (int i = 0; i < 4; ++i) {
    constexpr float kX[] = {-9, -4.4f, 5, 9.6f}, kY[] = {-2, 8, 8, -3};
    const float len = 7 + 5 * std::sin(t * 1.3f + float(i) * 1.7f) + 3 * Hash(i, 113);
    s.Box(kX[i] * 1.4f - 1.5f, kY[i] * 1.4f, kX[i] * 1.4f + 1.5f, kY[i] * 1.4f + len, 0xFFC944, 1, 1.5f);
    s.Dot(kX[i] * 1.4f, kY[i] * 1.4f + len, 2.2f, 0xFFC944, 1, 12);
  }
  PizzaSlice(s, 0, -1, 1.65f, turn, 0);
  s.Finish(0x6A0F1C, 0.6f, 0xFFD27A);
}

namespace {
void Donut(const Scene& s, float x, float y, float r, float turn, uint32_t icing, int sprinkles) {
  s.Dot(x + r * 0.05f, y + r * 0.08f, r, 0xC88444, 1, 28);
  ImVec2 pts[28];  // the icing's wavy edge
  for (int i = 0; i < 28; ++i) {
    const float an = 6.2832f * float(i) / 28, rr = r * (0.86f + 0.05f * std::sin(float(i) * 1.35f + turn));
    pts[i] = s.P(x + std::cos(an + turn) * rr, y + std::sin(an + turn) * rr);
  }
  FillShape(s.d, pts, 28, s.C(icing));
  s.Ring(x, y, r * 0.66f, r * 0.66f, 3.5f, 4.8f, 0xFFFFFF, 0.55f, r * 0.10f, 10);
  constexpr uint32_t kSprinkle[] = {0xFFFFFF, 0xFFE24A, 0x5AD8FF, 0x7AF08A, 0xFF5A5A};
  for (int i = 0; i < sprinkles; ++i) {
    const float an = turn + 6.2832f * (float(i) + 0.5f * Hash(i, 121)) / float(sprinkles), rr = r * (0.42f + 0.38f * Hash(i, 122)), b = 6.28f * Hash(i, 123) + turn;
    const float px = x + std::cos(an) * rr, py = y + std::sin(an) * rr, l = r * 0.06f;
    s.Line(px - std::cos(b) * l, py - std::sin(b) * l, px + std::cos(b) * l, py + std::sin(b) * l, kSprinkle[i % 5], 1, r * 0.055f);
  }
  s.Dot(x, y, r * 0.30f, 0x9A5E2A, 1, 18);
  s.Dot(x + r * 0.03f, y + r * 0.05f, r * 0.26f, 0x7FD6D0, 1, 18);
}
}  // namespace

// Donut Shop: pink icing, sprinkles and a rack of the others rolling by.
void DonutShop(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x8FE3DC, 0x6FC8C8);
  for (int i = 0; i < 40; ++i) {  // candy stripes
    const float x = s.Left() - 40 + float(i) * 24 + std::fmod(t * 6, 24.0f);
    if (x < s.Right()) s.Shape({{x, 37}, {x + 12, 37}, {x + 40, -37}, {x + 28, -37}}, 0xFFFFFF, 0.22f);
  }
  constexpr uint32_t kIcing[] = {0x7A4526, 0xFFF1D6, 0xB48CFF, 0xFF9A3A, 0x5A2E1A};
  for (int i = 0; i < 9; ++i) {
    const float span = 190, x = std::fmod(float(i) * 42 + t * 13 * (i % 2 ? 1.0f : -1.0f) + 1900, span) - span / 2 + 10, y = i % 2 ? 22.0f : -22.0f;
    Donut(s, x, y, 12, (i % 2 ? 1.0f : -1.0f) * t * 13 / 12, kIcing[i % 5], 9);
  }
  s.Dot(2, 4, 33, 0x2A6A70, 0.25f, 34);
  Donut(s, 0, 0, 31, t * 0.35f, 0xFF7AB8, 34);
  s.Finish(0x1E6A70, 0.62f, 0xFF9ACB);
}

// Ramen Night: a steaming bowl under paper lanterns on a wet neon street.
void RamenNight(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x120A28, 0x2C1244, 0x5A1C48);
  for (int i = 0; i < 16; ++i) {  // buildings, lit windows
    const float x = s.Across(float(i) / 15) - 6, h = 24 + 30 * Hash(i, 131);
    s.Box(x, 26 - h, x + 15, 26, i % 2 ? 0x1E1238 : 0x261744);
    for (int j = 0; j < 6; ++j)
      if (Hash(i * 7 + j, 132) > 0.4f) s.Box(x + 2 + 5 * float(j % 2), 29 - h + 7 * float(j / 2), x + 5 + 5 * float(j % 2), 32 - h + 7 * float(j / 2), j % 3 ? 0xFFD27A : 0x6FE8FF, 0.65f);
  }
  const float hum = 0.8f + 0.2f * std::sin(t * 17);
  s.Bloom(64, -14, 26, 18, 0x4AE8FF, 0.5f * hum);
  s.Frame(48, -24, 80, -6, 0x9AF6FF, hum, 1.3f, 2);
  s.Text("OPEN 24H", 64, -15, 5.6f, 0xFFB3E0, hum);
  s.Floor(24, 0x7A4A2E, 0x3E2218);
  s.Line(s.Left(), 24.5f, s.Right(), 24.5f, 0xC98A5A, 0.9f, 1);
  for (int i = 0; i < 7; ++i) {  // lanterns on a string, swinging
    const float x = -96 + 32 * float(i), w = 1.6f * std::sin(t * 1.3f + float(i));
    s.Line(x - 16, -37, x + 16, -34, 0x0A0614, 1, 0.8f);
    if (x == 0) continue;
    s.Bloom(x + w, -25, 17, 15, 0xFF6A3A, 0.45f);
    s.Oval(x + w, -25, 7, 8, 0xF0432E, 1, 20), s.Oval(x + w, -25, 3, 8, 0xFF8A5A, 0.8f, 16);
    s.Box(x + w - 3, -34, x + w + 3, -32, 0x1A0E14), s.Box(x + w - 3, -18, x + w + 3, -16, 0x1A0E14);
    s.Line(x + w, -16, x + w, -11, 0xFFD24A, 1, 0.9f);
  }
  // The bowl, broth, noodles, egg, fish cake, greens; chopsticks lifting.
  const float lift = 2.5f * std::sin(t * 1.5f);
  s.Oval(0, 35, 26, 3, 0x1E100C, 0.7f, 22);
  s.Shape({{-31, 6}, {31, 6}, {27, 20}, {16, 32}, {-16, 32}, {-27, 20}}, 0xD8262E);
  s.Shape({{-31, 6}, {-22, 6}, {-17, 22}, {-10, 32}, {-16, 32}, {-27, 20}}, 0xFF5F54, 0.7f);
  s.Box(-11, 31, 11, 35, 0xA8161E);
  for (int i = -2; i <= 2; ++i) s.Frame(float(i) * 11 - 3.4f, 14, float(i) * 11 + 3.4f, 20, 0xFFE9C4, 0.95f, 1.2f);
  s.Oval(0, 5, 32, 8.4f, 0xFFF4E6, 1, 34), s.Oval(0, 5.4f, 29, 6.8f, 0xD98A2E, 1, 32);
  for (int i = 0; i < 9; ++i) s.Ring(-13 + 4 * float(i), 6, 7, 3, 0.3f + float(i), 4.4f + float(i), 0xFFE3A0, 1, 1.4f, 9);
  for (int i = 0; i < 6; ++i) {
    const float x = 2 + 1.8f * float(i);
    s.Curve({x - 1, 5}, {x + 2 * std::sin(t * 2 + float(i)), -4}, {x + 1, -10}, {7 + 1.5f * float(i), -19 + lift}, 0xFFE9B0, 1, 1.4f, 9);
  }
  s.ShapeAt({{0, 0}, {46, -5}, {46, -3.4f}, {0, 1.4f}}, -2, -17 + lift, 1, -0.24f, 1, 0x8A4A24), s.ShapeAt({{0, 0}, {46, -5}, {46, -3.4f}, {0, 1.4f}}, -2, -21 + lift, 1, -0.17f, 1, 0xA85E30);
  s.Oval(-17, 3, 7, 4.6f, 0xFFFFFF, 1, 18), s.Oval(-17, 3, 3.8f, 2.6f, 0xFF9A2E, 1, 14);
  s.Oval(-4, 7.4f, 5, 3, 0xFFFFFF, 1, 16), s.Ring(-4, 7.4f, 2.8f, 1.6f, t, t + 4.6f, 0xFF6FA0, 1, 0.9f, 10);
  for (int i = 0; i < 6; ++i) s.Dot(-10 + 26 * Hash(i, 133), 3 + 6 * Hash(i, 134), 1, 0x5AC85A, 1, 8);
  s.Shape({{19, 5}, {27, -12}, {31, -10}, {26, 6}}, 0x1E3A2E);
  for (int i = 0; i < 7; ++i) {
    const float f = std::fmod(t * 0.35f + Hash(i, 135), 1.0f), x = -18 + 36 * Hash(i, 136) + 4 * std::sin(t * 1.5f + float(i));
    s.Bloom(x, 0 - 40 * f, 6 + 8 * f, 6 + 6 * f, 0xFFFFFF, 0.36f * std::sin(f * 3.1416f));
  }
  s.Finish(0x120A28, 0.55f, 0xFF7A5A);
}

// Sushi Train: the belt never stops, and everything on it looks pleased about that.
void SushiTrain(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0xF6E7CC, 0xE3C79A);
  s.Dot(0, -2, 30, 0xE2383A, 0.92f, 44);
  for (int i = 0; i < 28; ++i) {  // seigaiha: the fan pattern along the wall
    const float x = s.Left() + float(i) * 17;
    if (x > s.Right()) break;
    for (int k = 0; k < 3; ++k) s.Ring(x, -28, 8.5f - 2.7f * float(k), 8.5f - 2.7f * float(k), 3.1416f, 6.2832f, 0x2E5A8A, 0.4f, 0.9f, 8);
  }
  s.Floor(18, 0x4A4E5C, 0x2A2D38);
  s.Box(s.Left(), 17, s.Right(), 20, 0xB0B6C4), s.Box(s.Left(), 33, s.Right(), 35, 0x8A909E);
  const float gap = 47, off = std::fmod(t * 15, gap * 5);
  for (float x = s.Left() - std::fmod(t * 15, 9.0f); x < s.Right(); x += 9) s.Line(x, 20, x - 3, 33, 0x1C1E28, 0.8f, 1);
  const int n0 = int(std::floor((s.Left() + off) / gap)) - 1, n1 = int(std::ceil((s.Right() + off) / gap)) + 1;
  for (int n = n0; n <= n1; ++n) {
    const float x = float(n) * gap - off, y = 18 + 0.5f * std::sin(t * 8 + float(n));
    if (x < -90 || x > 130) continue;  // off to the sides, under the text
    const int kind = ((n % 5) + 5) % 5;
    constexpr uint32_t kPlate[] = {0x3A7AD8, 0xE2A03A, 0x3AA87A, 0xD8567A, 0x7A5AD0};
    s.Oval(x, y + 5, 21, 4.4f, 0x14151C, 0.4f, 22);
    s.Oval(x, y + 3, 21, 4.6f, kPlate[kind], 1, 26), s.Oval(x, y + 2, 17, 3.2f, 0xFFFFFF, 1, 22);
    float fy = y - 7;
    if (kind == 1 || kind == 4) {  // a roll, standing
      s.Box(x - 11, y - 14, x + 11, y + 2, 0x1E3A2C, 1, 3), s.Oval(x, y - 14, 11, 4, 0x1E3A2C, 1, 22), s.Oval(x, y - 14.2f, 9.6f, 3.2f, 0xFFFFFF, 1, 20);
      s.Oval(x, y - 14.4f, 5, 1.8f, kind == 1 ? 0xFF7A4A : 0x7AC85A, 1, 14);
      fy = y - 6;
    } else {  // nigiri: rice, then what's on it
      const uint32_t top = kind == 0 ? 0xFF7A54 : kind == 2 ? 0xFFD24A : 0xE83A4A;
      s.Box(x - 14, y - 10, x + 14, y + 2, 0xFFFFFF, 1, 5);
      s.Shape({{x - 17, y - 7}, {x - 14, y - 13}, {x + 12, y - 15}, {x + 18, y - 9}, {x + 15, y - 6.5f}, {x - 13, y - 5}}, top);
      for (int k = 0; k < 4 && kind != 2; ++k) s.Line(x - 9 + 6 * float(k), y - 13, x - 12 + 6 * float(k), y - 6.6f, 0xFFFFFF, 0.65f, 1);
      if (kind == 2) s.Box(x - 3.4f, y - 15, x + 3.4f, y + 2, 0x1E3A2C);
      fy = y - 2.6f;
    }
    const uint32_t ink = kind == 1 || kind == 4 ? 0xFFFFFF : 0x2A2028;
    s.Dot(x - 5, fy, 1.4f, ink, 1, 8), s.Dot(x + 5, fy, 1.4f, ink, 1, 8), s.Ring(x, fy, 2, 1.8f, 0.2f, 2.94f, ink, 1, 0.9f, 6);
    s.Oval(x - 8, fy + 2, 1.7f, 1, 0xFF8AA0, 0.9f, 8), s.Oval(x + 8, fy + 2, 1.7f, 1, 0xFF8AA0, 0.9f, 8);
  }
  s.Finish(0x3A2A20, 0.72f, 0xE2383A);
}

// Movie Night: the curtain's up, the popcorn won't stay in the bucket.
void MovieNight(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0x1A0610, 0x3A0A1A);
  for (float x = s.Left(); x < s.Right(); x += 12) {  // curtain folds
    s.d->AddRectFilledMultiColor(s.P(x, -37), s.P(x + 6, 37), s.C(0x6A0E22), s.C(0xC01E3A), s.C(0x9A162E), s.C(0x4A0816));
    s.d->AddRectFilledMultiColor(s.P(x + 6, -37), s.P(x + 12, 37), s.C(0xC01E3A), s.C(0x6A0E22), s.C(0x4A0816), s.C(0x9A162E));
  }
  const float flick = 0.85f + 0.15f * std::sin(t * 23) * std::sin(t * 7);
  GradientTriangle(s.d, s.P(120, -44), s.P(-60, 44), s.P(40, 60), s.C(0xFFF6D8, 0.8f * flick), s.C(0xFFF6D8, 0.10f));
  s.Bloom(0, -4, 60, 44, 0xFFE9B0, 0.45f * flick);
  // Kernels popping out and falling back; then the bucket in front.
  const auto kernel = [&](float x, float y, float k, int i) {
    s.Dot(x - 2 * k, y, 2.7f * k, 0xFFF3C8, 1, 10), s.Dot(x + 2 * k, y - 0.4f * k, 2.9f * k, 0xFFF9E4, 1, 10), s.Dot(x, y - 2.4f * k, 2.7f * k, 0xFFFFFF, 1, 10);
    s.Dot(x + 0.4f * k, y + 0.6f * k, 1.3f * k, i % 2 ? 0xF2B84A : 0xE09A2E, 1, 8);
  };
  for (int i = 0; i < 16; ++i) {
    const float f = std::fmod(t * 0.62f + Hash(i, 141), 1.0f), vx = (Hash(i, 142) - 0.5f) * 110, x = 8 * (Hash(i, 143) - 0.5f) + vx * f;
    kernel(x, -8 - (100 + 40 * Hash(i, 144)) * f * (1 - f) + 44 * f * f, 1 + 0.3f * Hash(i, 145), i);
  }
  for (int i = 0; i < 19; ++i) kernel(-19 + 38 * std::fmod(float(i) * 0.382f, 1.0f), -5 - 7 * Hash(i, 146) * (1 - std::fabs(float(i % 7) - 3) / 5), 1.35f, i);
  s.Shape({{-23, -3}, {23, -3}, {17, 36}, {-17, 36}}, 0xFFFFFF);
  for (int i = 0; i < 4; ++i) {
    const float f0 = (float(i) * 2) / 7, f1 = (float(i) * 2 + 1) / 7;
    s.Shape({{-23 + 46 * f0, -3}, {-23 + 46 * f1, -3}, {-17 + 34 * f1, 36}, {-17 + 34 * f0, 36}}, 0xE2283A);
  }
  s.Oval(0, 16, 13, 7.4f, 0xFFD24A, 1, 24), s.Text("POP", 0, 16, 11, 0xB0142A);
  s.Shape({{-23, -3}, {-18.4f, -3}, {-14, 36}, {-17, 36}}, 0x000000, 0.10f), s.Shape({{23, -3}, {17, -3}, {13, 36}, {17, 36}}, 0x000000, 0.16f);
  // 3D glasses.
  const float gx = 47, gy = 22 + std::sin(t * 1.6f);
  s.Shape({{gx - 15, gy - 6}, {gx + 15, gy - 9}, {gx + 16, gy + 4}, {gx + 3, gy + 6}, {gx + 0.5f, gy + 1}, {gx - 2, gy + 6.6f}, {gx - 14, gy + 7}}, 0xF6F6F2);
  s.Shape({{gx - 13, gy - 4}, {gx - 2, gy - 5}, {gx - 3, gy + 4.4f}, {gx - 12, gy + 5}}, 0xE8283A), s.Shape({{gx + 2, gy - 5.5f}, {gx + 13, gy - 6.6f}, {gx + 14, gy + 2}, {gx + 4, gy + 4}}, 0x2AB8F0);
  // A ticket.
  s.ShapeAt({{-13, -6}, {13, -6}, {13, -2}, {11, 0}, {13, 2}, {13, 6}, {-13, 6}, {-13, 2}, {-11, 0}, {-13, -2}}, -46, 21, 1, -0.25f + 0.05f * std::sin(t * 2), 1, 0xFFC93A);
  s.Text("ADMIT 1", -46, 21, 6, 0x7A3A00);
  s.Finish(0x1A0610, 0.6f, 0xFFD27A);
}

// Maple Stack: pancakes, butter and a slow pour of syrup on a lumberjack's shirt.
void MapleStack(const Canvas& c) {
  const Scene s(c);
  const float t = s.t;
  s.Sky(0xB01E28, 0x8A1420);  // buffalo plaid
  for (float x = s.Left(); x < s.Right(); x += 28) s.Box(x, -37, x + 14, 37, 0x120A0C, 0.5f);
  for (const float y : {-37.0f, -9.0f, 19.0f}) s.Box(s.Left(), y, s.Right(), y + 14, 0x120A0C, 0.5f);
  for (float x = s.Left(); x < s.Right(); x += 28) s.Line(x + 21, -37, x + 21, 37, 0xFFB0A0, 0.12f, 0.8f);
  s.Bloom(0, 4, 60, 44, 0xFFC87A, 0.4f);
  s.Oval(0, 32, 39, 6, 0x1E0A0C, 0.5f, 28), s.Oval(0, 30, 38, 5.6f, 0xF4F6FA, 1, 32), s.Oval(0, 29.4f, 31, 4, 0xD8DEE8, 1, 28);
  for (int i = 0; i < 5; ++i) {
    const float y = 26 - 6.6f * float(i), dx = 1.6f * (Hash(i, 151) - 0.5f) * 3;
    s.Box(dx - 26, y - 4, dx + 26, y + 1.6f, 0xD98E3E, 1, 2.8f), s.Oval(dx, y - 4, 26, 4.4f, i == 4 ? 0xE8A24A : 0xB86A26, 1, 30);
  }
  // Syrup: the pool on top, runs down the side at their own pace, the pour from the jug.
  const uint32_t syrup = 0x8A3A0A;
  s.Oval(0, -4.6f, 21, 3.4f, syrup, 1, 28);
  for (int i = 0; i < 7; ++i) {
    constexpr float kX[] = {-20, -13, -6, 3, 10, 16, 21};
    const float len = 12 + 12 * Hash(i, 152) + 4 * std::sin(t * 0.9f + float(i) * 1.4f), top = -4.6f + 0.004f * kX[i] * kX[i];
    s.Box(kX[i] - 1.9f, top, kX[i] + 1.9f, top + len, syrup, 1, 1.9f), s.Dot(kX[i], top + len, 2.6f, syrup, 1, 12);
    s.Line(kX[i] - 0.8f, top + 2, kX[i] - 0.8f, top + len, 0xE0883A, 0.7f, 0.7f);
  }
  s.Oval(-7, -5.6f, 7, 0.9f, 0xE0883A, 0.8f, 14);
  const float sway = 0.7f * std::sin(t * 3);
  s.Shape({{8 + sway, -38}, {11 + sway, -38}, {10.4f, -6}, {8.6f, -6}}, syrup), s.Line(9 + sway, -36, 9.2f, -8, 0xE0883A, 0.9f, 0.7f);
  s.ShapeAt({{-6, -3}, {6, -5}, {7, 1.4f}, {-5, 3.6f}}, -4, -9, 1, 0.1f, 1, 0xFFE27A), s.ShapeAt({{-6, -3}, {6, -5}, {3, -7.4f}, {-8, -5}}, -4, -9, 1, 0.1f, 1, 0xFFF4B8);
  for (int i = 0; i < 9; ++i) {  // maple leaves drifting
    const ImVec2 p = s.Falling(i, 9, 7, 460);
    if (std::fabs(p.x) < 30) continue;
    s.ShapeAt({{0, -5}, {1.4f, -2.4f}, {3.6f, -3.4f}, {3.2f, -0.6f}, {5, 0.4f}, {2.4f, 2.2f}, {0.5f, 2.2f}, {0.4f, 5}, {-0.4f, 5}, {-0.5f, 2.2f},
               {-2.4f, 2.2f}, {-5, 0.4f}, {-3.2f, -0.6f}, {-3.6f, -3.4f}, {-1.4f, -2.4f}},
              p.x, p.y, 1.1f, 0.7f * std::sin(t + float(i)) + float(i), 1, i % 2 ? 0xFF8A2E : 0xFFC23A, 0.95f);
  }
  s.Finish(0x3A0A10, 0.6f, 0xFFC87A);
}

}  // namespace nhl::ui::scorer_backgrounds
