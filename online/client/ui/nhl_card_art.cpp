#include "online/client/ui/nhl_card_art.h"

#include <cstring>

#include "online/client/ui/nhl_card_draw.h"

// Painted card backgrounds. The picture does the work; what moves is the camera (a slow drift), the hero (bobbing,
// swaying, turning a little on the beat) and the air in front of it: snow, bubbles, sparks, a sheen of light.

namespace nhl::ui::scorer_backgrounds {
namespace {

// What floats in the air.
enum class Fx { kNone, kSnow, kBubbles, kEmbers, kPetals, kRain, kConfetti, kDust, kSteam, kStars };

// How the hero moves: units (1/74 of the card's height) up and down and to the sides, radians of turn, seconds a beat.
struct Move {
  float bob, sway, tilt, beat;
};
struct Look {
  const char* id;
  Fx fx;
  int count;
  uint32_t fx_rgb;
  Move move;
  float pulse;  // the hero swells by this much on the beat
  float sheen;  // a band of light crossing every few seconds, this strong
  uint32_t glow;  // light round the hero, breathing
  float glow_a;
};
constexpr Look kLooks[] = {
    {"classic", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.16f, 0, 0.0f},
    {"frozen_pond", Fx::kSnow, 34, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFFC060, 0.10f},
    {"retro_arcade", Fx::kStars, 8, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFF2AA0, 0.16f},
    {"neon", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFF3A9A, 0.20f},
    {"zamboni", Fx::kDust, 16, 0xE8F4FF, {0.5f, 1.5f, 0.0f, 0.55f}, 0.0f, 0.0f, 0, 0.0f},
    {"broadcast", Fx::kStars, 8, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.025f, 0.34f, 0, 0.0f},
    {"tournament_champion", Fx::kConfetti, 26, 0xFFC83A, {0.8f, 0.0f, 0.0f, 3.2f}, 0.0f, 0.30f, 0xFFB040, 0.16f},
    {"frutiger_aero", Fx::kBubbles, 14, 0xFFFFFF, {1.6f, 0.0f, 0.02f, 4.5f}, 0.0f, 0.12f, 0, 0.0f},
    {"frutiger_metro", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.0f, 0.9f}, 0.030f, 0.0f, 0, 0.0f},
    {"y2k_chrome", Fx::kStars, 14, 0xFFFFFF, {1.8f, 0.0f, 0.05f, 4.0f}, 0.0f, 0.26f, 0, 0.0f},
    {"vaporwave", Fx::kStars, 10, 0xFFD0F0, {1.7f, 0.0f, 0.05f, 3.4f}, 0.0f, 0.0f, 0xFF4AB0, 0.14f},
    {"northern_lights", Fx::kSnow, 18, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0, 0.0f},
    {"goal_light", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFF2010, 0.30f},
    {"duck_pond", Fx::kStars, 8, 0xFFFFFF, {1.4f, 1.6f, 0.035f, 2.6f}, 0.0f, 0.0f, 0, 0.0f},
    {"shark_week", Fx::kBubbles, 22, 0xBFEFFF, {1.4f, 2.4f, 0.025f, 3.4f}, 0.0f, 0.0f, 0, 0.0f},
    {"space_cat", Fx::kDust, 16, 0xFFFFFF, {1.4f, 0.6f, 0.03f, 4.2f}, 0.0f, 0.0f, 0, 0.0f},
    {"penguin_slide", Fx::kSnow, 30, 0xFFFFFF, {1.0f, 2.2f, 0.03f, 1.3f}, 0.0f, 0.0f, 0, 0.0f},
    {"angry_goose", Fx::kDust, 14, 0xFFD890, {0.7f, 2.6f, 0.018f, 1.1f}, 0.0f, 0.0f, 0, 0.0f},
    {"octo_toss", Fx::kSnow, 16, 0xFFFFFF, {1.3f, 1.0f, 0.03f, 2.4f}, 0.0f, 0.0f, 0, 0.0f},
    {"capybara_spa", Fx::kSteam, 12, 0xE8F4FF, {0.6f, 0.0f, 0.008f, 4.0f}, 0.0f, 0.0f, 0, 0.0f},
    {"dino_skate", Fx::kDust, 22, 0xE0FFF4, {0.8f, 2.4f, 0.02f, 0.9f}, 0.0f, 0.0f, 0, 0.0f},
    {"jellyfish_drift", Fx::kBubbles, 20, 0xFFD0FF, {2.2f, 0.8f, 0.03f, 3.6f}, 0.02f, 0.0f, 0, 0.0f},
    {"crab_rave", Fx::kStars, 16, 0xFFE080, {1.6f, 1.4f, 0.05f, 0.5f}, 0.0f, 0.0f, 0xFF4AE0, 0.16f},
    {"koi_pond", Fx::kPetals, 10, 0xFFB0C8, {0.6f, 1.8f, 0.03f, 3.2f}, 0.0f, 0.0f, 0, 0.0f},
    {"trash_panda", Fx::kNone, 0, 0, {0.5f, 0.0f, 0.015f, 2.6f}, 0.0f, 0.0f, 0xFFB040, 0.10f},
    {"yeti_sighting", Fx::kSnow, 46, 0xFFFFFF, {0.6f, 1.0f, 0.012f, 2.8f}, 0.0f, 0.0f, 0, 0.0f},
    {"pizza_party", Fx::kSteam, 16, 0xFFF0E0, {0.0f, 0.0f, 0.012f, 5.0f}, 0.0f, 0.0f, 0, 0.0f},
    {"donut_shop", Fx::kNone, 0, 0, {1.6f, 0.8f, 0.06f, 3.2f}, 0.0f, 0.10f, 0, 0.0f},
    {"ramen_night", Fx::kSteam, 18, 0xFFE8D8, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFF9040, 0.10f},
    {"sushi_train", Fx::kNone, 0, 0, {0.0f, 3.4f, 0.0f, 5.0f}, 0.0f, 0.0f, 0xFF8040, 0.10f},
    {"movie_night", Fx::kNone, 0, 0, {0.4f, 0.0f, 0.0f, 0.35f}, 0.0f, 0.0f, 0xFFF0D0, 0.16f},
    {"maple_stack", Fx::kSteam, 12, 0xFFE8D0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.16f, 0xFFA040, 0.10f},
    {"beam_me_up", Fx::kDust, 16, 0x9AFFE0, {3.0f, 0.8f, 0.12f, 2.6f}, 0.0f, 0.0f, 0x5AFFD0, 0.18f},
    {"potion_lab", Fx::kBubbles, 18, 0xA0FFC0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0x40FF80, 0.26f},
    {"ghost_party", Fx::kConfetti, 22, 0xFFC01E, {1.5f, 0.8f, 0.03f, 2.2f}, 0.0f, 0.0f, 0, 0.0f},
    {"disco_fever", Fx::kStars, 24, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.26f, 0xFF4AC0, 0.18f},
    {"kaiju_attack", Fx::kEmbers, 30, 0xFFC060, {0.6f, 1.2f, 0.012f, 3.0f}, 0.0f, 0.0f, 0x5AE8FF, 0.20f},
    {"pixel_quest", Fx::kNone, 0, 0, {1.4f, 0.0f, 0.0f, 0.8f}, 0.0f, 0.0f, 0, 0.0f},
    {"pinball", Fx::kStars, 8, 0xFFFFFF, {0.0f, 2.2f, 0.0f, 2.6f}, 0.0f, 0.18f, 0xFF3A9A, 0.16f},
    {"claw_machine", Fx::kNone, 0, 0, {0.0f, 1.4f, 0.0f, 3.0f}, 0.0f, 0.12f, 0, 0.0f},
    {"bubble_hockey", Fx::kNone, 0, 0, {0.0f, 2.0f, 0.02f, 1.3f}, 0.0f, 0.14f, 0, 0.0f},
    {"lava_lamp", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFF5A3A, 0.34f},
    {"mixtape", Fx::kNone, 0, 0, {1.0f, 0.0f, 0.025f, 2.8f}, 0.0f, 0.20f, 0, 0.0f},
    {"flying_toast", Fx::kStars, 14, 0xFFFFFF, {2.0f, 1.6f, 0.04f, 1.6f}, 0.0f, 0.0f, 0, 0.0f},
    {"screensaver", Fx::kNone, 0, 0, {0.8f, 1.4f, 0.01f, 4.0f}, 0.0f, 0.20f, 0, 0.0f},
    {"cherry_blossom", Fx::kPetals, 24, 0xFFB0D0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFFF0E0, 0.12f},
    {"campfire", Fx::kEmbers, 30, 0xFFA040, {0.0f, 0.0f, 0.0f, 0.4f}, 0.022f, 0.0f, 0xFF7A20, 0.40f},
    {"thunderstorm", Fx::kRain, 34, 0xB8C8FF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFFE090, 0.20f},
    {"great_wave", Fx::kNone, 0, 0, {1.2f, 2.0f, 0.018f, 3.6f}, 0.0f, 0.0f, 0, 0.0f},
    {"snow_globe", Fx::kStars, 8, 0xFFE0A0, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.16f, 0xFFC060, 0.12f},
    {"hot_air_balloons", Fx::kNone, 0, 0, {2.0f, 0.8f, 0.02f, 4.2f}, 0.0f, 0.0f, 0, 0.0f},
    {"comic_pow", Fx::kNone, 0, 0, {0.0f, 0.0f, 0.022f, 1.1f}, 0.05f, 0.0f, 0, 0.0f},
    {"chalk_talk", Fx::kDust, 14, 0xFFFFFF, {0.0f, 0.0f, 0.0f, 1.0f}, 0.0f, 0.0f, 0xFFF0D0, 0.14f},
};

const Look& LookOf(const char* id) {
  for (const Look& l : kLooks)
    if (!std::strcmp(l.id, id)) return l;
  return kLooks[0];
}

// The whole texture in a rectangle, seen through `left` and `right`: its colour at each side.
void Strip(ImDrawList* d, ImTextureID tex, ImVec2 a, ImVec2 b, float u0, float u1, ImU32 left, ImU32 right) {
  const int first = d->VtxBuffer.Size;
  d->AddImage(tex, a, b, ImVec2(u0, 0), ImVec2(u1, 1), IM_COL32_WHITE);
  if (d->VtxBuffer.Size != first + 4) return;
  for (int k = 0; k < 4; ++k) d->VtxBuffer[first + k].col = k == 1 || k == 2 ? right : left;
}

// The scene behind, `ph` high round (x, y), its two ends fading into the card's own dark (`soft`).
void Backdrop(ImDrawList* d, ImTextureID tex, float x, float y, float ph, uint32_t tint, float a, bool soft) {
  const float w = ph * 4, x0 = x - w / 2, y0 = y - ph / 2, y1 = y + ph / 2;
  const ImU32 on = Color(tint, a), off = Color(tint, 0);
  if (!soft) return Strip(d, tex, ImVec2(x0, y0), ImVec2(x0 + w, y1), 0, 1, on, on);
  constexpr float kEnd = 0.16f;
  Strip(d, tex, ImVec2(x0, y0), ImVec2(x0 + w * kEnd, y1), 0, kEnd, off, on);
  Strip(d, tex, ImVec2(x0 + w * kEnd, y0), ImVec2(x0 + w * (1 - kEnd), y1), kEnd, 1 - kEnd, on, on);
  Strip(d, tex, ImVec2(x0 + w * (1 - kEnd), y0), ImVec2(x0 + w, y1), 1 - kEnd, 1, on, off);
}

void Air(const Scene& s, const Look& l, int from, int to) {
  const float t = s.t;
  for (int i = from; i < to; ++i) {
    const float h1 = Hash(i, 1), h2 = Hash(i, 2), h3 = Hash(i, 3), near = 0.6f + 0.9f * h1;
    const float x = s.Across(h2);
    // Up from the bottom or down from the top, once round every 90 units.
    const float down = std::fmod(90 * h3 + t * near * 9, 90.0f) - 45, up = -(std::fmod(90 * h3 + t * near * 11, 90.0f) - 45);
    const float sway = std::sin(t * (0.7f + h1) + 6.28f * h3);
    switch (l.fx) {
      case Fx::kSnow: s.Dot(x + 3 * sway, down, 0.75f * near, l.fx_rgb, 0.8f, 8); break;
      case Fx::kDust: s.Dot(x + 6 * std::sin(t * 0.3f + 9 * h3), up * 0.8f, 0.45f * near, l.fx_rgb, 0.35f + 0.3f * sway, 6); break;
      case Fx::kEmbers: s.Dot(x * 0.8f + 4 * sway, up, 0.55f * near, l.fx_rgb, 0.45f + 0.45f * std::sin(t * 7 * near + 9 * h3), 6); break;
      case Fx::kBubbles:
        s.Circle(x + 1.6f * sway, up, 1.5f * near, l.fx_rgb, 0.55f, 0.35f, 14);
        s.Dot(x + 1.6f * sway - 0.5f * near, up - 0.5f * near, 0.35f * near, 0xFFFFFF, 0.8f, 6);
        break;
      case Fx::kPetals: s.Tilted(x + 7 * sway, down, 1.5f * near, 0.8f * near, t * near + 6 * h3, l.fx_rgb, 0.9f, 8); break;
      case Fx::kConfetti: {
        static constexpr uint32_t kPaper[] = {0xFF3D7A, 0x2AC8FF, 0x5AFF8A};
        const float turn = std::cos(t * 3 * near + 6 * h1);
        s.Tilted(x + 4 * sway, down, 1.1f, 0.25f + 0.55f * std::fabs(turn), t * near + 6 * h3, i % 2 ? l.fx_rgb : kPaper[i / 2 % 3], 0.95f, 6);
        break;
      }
      case Fx::kRain: {
        const float y = std::fmod(90 * h3 + t * 95 * near, 90.0f) - 45;
        s.Line(x, y, x - 1.4f, y + 7 * near, l.fx_rgb, 0.28f, 0.35f);
        break;
      }
      case Fx::kSteam: {
        const float f = std::fmod(h3 + t * 0.13f * near, 1.0f), sx = 34 * (h2 - 0.5f) + 5 * f * sway;
        s.Bloom(sx, 6 - 46 * f, 5 + 9 * f, 6 + 9 * f, l.fx_rgb, 0.17f * std::sin(3.1416f * f));
        break;
      }
      case Fx::kStars: {
        const float f = std::fmod(h3 + t * (0.28f + 0.2f * h1), 1.0f);
        s.Twinkle(x, -33 + 66 * Hash(i + 50 * int(h3 + t * (0.28f + 0.2f * h1)), 4), 3.4f * near * std::sin(3.1416f * f), l.fx_rgb, 0.85f);
        break;
      }
      case Fx::kNone: return;
    }
  }
}

// How bright the lightning is: a double flash every few seconds.
float Flash(float t) {
  const float f = std::fmod(t, 4.6f);
  const auto one = [&](float at, float fade) { return f < at ? 0.0f : std::exp(-(f - at) * fade); };
  return std::clamp(one(1.6f, 9) + 0.9f * one(1.95f, 3.2f), 0.0f, 1.0f);
}

// The goal light's two beams, turning.
void Beams(const Scene& s) {
  for (const float half : {0.0f, 3.1416f}) {
    const float turn = s.t * 3.4f + half, reach = std::cos(turn), a = 0.55f * std::fabs(reach), len = 190 * reach;
    if (std::fabs(reach) < 0.08f) continue;
    GradientTriangle(s.d, s.P(0, -3), s.P(len, -3 - 30), s.P(len, -3 + 30), s.C(0xFF4030, a), s.C(0xFF1008, 0));
    GradientTriangle(s.d, s.P(0, -3), s.P(len, -3 - 11), s.P(len, -3 + 11), s.C(0xFFC0A8, a), s.C(0xFF3018, 0));
  }
}

// Curtains of light sliding over the northern sky.
void Curtains(const Scene& s) {
  for (int i = 0; i < 9; ++i) {
    const float x = s.Across(std::fmod(Hash(i, 7) + s.t * (0.010f + 0.012f * Hash(i, 8)), 1.0f)), w = 9 + 14 * Hash(i, 9);
    const float a = 0.17f * (0.5f + 0.5f * std::sin(s.t * (0.9f + Hash(i, 10)) + 6.28f * Hash(i, 11)));
    const uint32_t rgb = i % 3 == 2 ? 0xA060FF : 0x50FFB0;
    GradientQuad(s.d, s.P(x - w, -37), s.P(x, -37), s.P(x, -4), s.P(x - w, -4), s.C(rgb, 0), s.C(rgb, a), s.C(rgb, 0), s.C(rgb, 0));
    GradientQuad(s.d, s.P(x, -37), s.P(x + w, -37), s.P(x + w, -4), s.P(x, -4), s.C(rgb, a), s.C(rgb, 0), s.C(rgb, 0), s.C(rgb, 0));
  }
}

void Paint(const Canvas& c, const char* id) {
  const Look& l = LookOf(id);
  const Scene s(c);
  const float t = s.t, u = s.u, w = c.max.x - c.min.x;
  // A little larger than the card, so the drift never shows an edge.
  float ph = 74 * u * 1.08f;
  if (c.bare) ph = std::max(ph, w / 4 * 1.08f);
  const Art art = ArtOf(id, ph);
  const bool own = l.fx == Fx::kNone && l.sheen > 0 && !std::strcmp(id, "classic");  // washed with the player's colour
  const uint32_t dark = own ? Mix(c.picture, 0x04060C, 0.82f) : art.dark, light = own ? Mix(c.picture, 0xFFFFFF, 0.5f) : art.light;
  s.d->AddRectFilled(c.min, c.max, s.C(dark));
  if (art.back) {
    const float zoom = 1 + 0.012f * std::sin(t * 0.31f), x = s.st.fx + 3.2f * u * std::sin(t * 0.42f), y = s.st.cy + 0.7f * u * std::sin(t * 0.27f);
    const uint32_t tint = own ? Mix(c.picture, 0xFFFFFF, 0.12f) : 0xFFFFFF;
    Backdrop(s.d, art.back, x, y, ph * zoom, tint, c.alpha, !c.bare);
    if (art.lit) Backdrop(s.d, art.lit, x, y, ph * zoom, tint, c.alpha * Flash(t), !c.bare);
    if (!std::strcmp(id, "goal_light")) Beams(s);
    if (!std::strcmp(id, "northern_lights")) Curtains(s);
    if (l.glow_a > 0) {
      const float breathe = 0.65f + 0.35f * std::sin(t * 2.1f) * std::sin(t * 0.9f + 1);
      s.Bloom(0, 0, 58, 40, l.glow, l.glow_a * breathe);
    }
    const int behind = l.count / 2;
    Air(s, l, 0, behind);
    if (art.hero) {
      const Move& m = l.move;
      const float beat = t * 6.2832f / m.beat, turn = m.tilt * std::sin(beat * 0.5f + 0.7f), size = 1 + l.pulse * (0.5f + 0.5f * std::sin(beat));
      float lift = m.bob * std::sin(beat);
      if (!std::strcmp(id, "pixel_quest")) lift = lift > 0 ? m.bob : 0;  // two frames, like the sprites it plays
      const ImVec2 at(s.st.fx + (0.9f * std::sin(t * 0.42f) + m.sway * std::sin(beat * 0.5f)) * u, s.st.cy + lift * u);
      const float hw = ph * 2 * size, hh = ph / 2 * size, cs = std::cos(turn), sn = std::sin(turn);
      const auto corner = [&](float px, float py) { return ImVec2(at.x + px * cs - py * sn, at.y + px * sn + py * cs); };
      s.d->AddImageQuad(art.hero, corner(-hw, -hh), corner(hw, -hh), corner(hw, hh), corner(-hw, hh), ImVec2(0, 0), ImVec2(1, 0),
                        ImVec2(1, 1), ImVec2(0, 1), s.C(0xFFFFFF));
    }
    Air(s, l, behind, l.count);
    if (l.sheen > 0) {
      const float x0 = s.Left() - 50 + (s.Right() - s.Left() + 100) * std::fmod(t / 4.2f + 0.05f, 1.0f);
      const ImU32 on = s.C(0xFFFFFF, l.sheen), off = s.C(0xFFFFFF, 0);
      GradientQuad(s.d, s.P(x0 - 10, -37), s.P(x0 + 10, -37), s.P(x0 - 12, 37), s.P(x0 - 32, 37), off, on, on, off);
      GradientQuad(s.d, s.P(x0 + 10, -37), s.P(x0 + 17, -37), s.P(x0 - 5, 37), s.P(x0 - 12, 37), on, off, off, on);
    }
  }
  s.Finish(dark, 0.72f, light, 0.45f);
}

}  // namespace

void Classic(const Canvas& c) { Paint(c, "classic"); }
void FrozenPond(const Canvas& c) { Paint(c, "frozen_pond"); }
void RetroArcade(const Canvas& c) { Paint(c, "retro_arcade"); }
void Neon(const Canvas& c) { Paint(c, "neon"); }
void Zamboni(const Canvas& c) { Paint(c, "zamboni"); }
void Broadcast(const Canvas& c) { Paint(c, "broadcast"); }
void TournamentChampion(const Canvas& c) { Paint(c, "tournament_champion"); }
void FrutigerAero(const Canvas& c) { Paint(c, "frutiger_aero"); }
void FrutigerMetro(const Canvas& c) { Paint(c, "frutiger_metro"); }
void Y2kChrome(const Canvas& c) { Paint(c, "y2k_chrome"); }
void Vaporwave(const Canvas& c) { Paint(c, "vaporwave"); }
void NorthernLights(const Canvas& c) { Paint(c, "northern_lights"); }
void GoalLight(const Canvas& c) { Paint(c, "goal_light"); }
void DuckPond(const Canvas& c) { Paint(c, "duck_pond"); }
void SharkWeek(const Canvas& c) { Paint(c, "shark_week"); }
void SpaceCat(const Canvas& c) { Paint(c, "space_cat"); }
void PenguinSlide(const Canvas& c) { Paint(c, "penguin_slide"); }
void AngryGoose(const Canvas& c) { Paint(c, "angry_goose"); }
void OctoToss(const Canvas& c) { Paint(c, "octo_toss"); }
void CapybaraSpa(const Canvas& c) { Paint(c, "capybara_spa"); }
void DinoSkate(const Canvas& c) { Paint(c, "dino_skate"); }
void JellyfishDrift(const Canvas& c) { Paint(c, "jellyfish_drift"); }
void CrabRave(const Canvas& c) { Paint(c, "crab_rave"); }
void KoiPond(const Canvas& c) { Paint(c, "koi_pond"); }
void TrashPanda(const Canvas& c) { Paint(c, "trash_panda"); }
void YetiSighting(const Canvas& c) { Paint(c, "yeti_sighting"); }
void PizzaParty(const Canvas& c) { Paint(c, "pizza_party"); }
void DonutShop(const Canvas& c) { Paint(c, "donut_shop"); }
void RamenNight(const Canvas& c) { Paint(c, "ramen_night"); }
void SushiTrain(const Canvas& c) { Paint(c, "sushi_train"); }
void MovieNight(const Canvas& c) { Paint(c, "movie_night"); }
void MapleStack(const Canvas& c) { Paint(c, "maple_stack"); }
void BeamMeUp(const Canvas& c) { Paint(c, "beam_me_up"); }
void PotionLab(const Canvas& c) { Paint(c, "potion_lab"); }
void GhostParty(const Canvas& c) { Paint(c, "ghost_party"); }
void DiscoFever(const Canvas& c) { Paint(c, "disco_fever"); }
void KaijuAttack(const Canvas& c) { Paint(c, "kaiju_attack"); }
void PixelQuest(const Canvas& c) { Paint(c, "pixel_quest"); }
void Pinball(const Canvas& c) { Paint(c, "pinball"); }
void ClawMachine(const Canvas& c) { Paint(c, "claw_machine"); }
void BubbleHockey(const Canvas& c) { Paint(c, "bubble_hockey"); }
void LavaLamp(const Canvas& c) { Paint(c, "lava_lamp"); }
void Mixtape(const Canvas& c) { Paint(c, "mixtape"); }
void FlyingToast(const Canvas& c) { Paint(c, "flying_toast"); }
void Screensaver(const Canvas& c) { Paint(c, "screensaver"); }
void CherryBlossom(const Canvas& c) { Paint(c, "cherry_blossom"); }
void Campfire(const Canvas& c) { Paint(c, "campfire"); }
void Thunderstorm(const Canvas& c) { Paint(c, "thunderstorm"); }
void GreatWave(const Canvas& c) { Paint(c, "great_wave"); }
void SnowGlobe(const Canvas& c) { Paint(c, "snow_globe"); }
void HotAirBalloons(const Canvas& c) { Paint(c, "hot_air_balloons"); }
void ComicPow(const Canvas& c) { Paint(c, "comic_pow"); }
void ChalkTalk(const Canvas& c) { Paint(c, "chalk_talk"); }

}  // namespace nhl::ui::scorer_backgrounds
