#include "renderer/core/nhl_scorer_backgrounds.h"

#include <algorithm>
#include <cctype>
#include <cmath>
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

#include "renderer/core/nhl_settings.h"
#include "src/account.h"
#include "src/lobby_pictures.h"
#include "src/name_tags.h"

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

// Classic: navy on the left into the main colour of the scorer's profile picture on the right (blue
// without one), a gloss on the top half,
// faint diagonal stripes on the right third and a light edge.
void Classic(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  const uint32_t right = Mix(c.picture, kNavy, 0.35f);
  c.draw->AddRectFilledMultiColor(c.min, c.max, Color(kNavy, c.alpha * 0.94f), Color(right, c.alpha * 0.94f),
                                  Color(right, c.alpha * 0.94f), Color(kNavy, c.alpha * 0.94f));
  c.draw->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, c.min.y + h * 0.48f), Color(0xFFFFFF, c.alpha * 0.10f),
                                  Color(0xFFFFFF, c.alpha * 0.10f), Color(0xFFFFFF, 0), Color(0xFFFFFF, 0));
  const float from = c.min.x + w * 0.55f;
  c.draw->PushClipRect(ImVec2(from, c.min.y), c.max, true);
  for (float sx = from - h; sx < c.max.x; sx += 14 * s)
    c.draw->AddLine(ImVec2(sx, c.max.y), ImVec2(sx + h, c.min.y), Color(0xFFFFFF, c.alpha * 0.05f), 5 * s);
  c.draw->PopClipRect();
  c.draw->AddRect(c.min, c.max, Color(0xFFFFFF, c.alpha * 0.22f), 0, 0, 1.0f * s);
}

// A repeatable pseudo-random number in 0..1 for (i, salt): confetti, cracks, flakes.
float Hash(int i, int salt) {
  uint32_t v = uint32_t(i) * 747796405u + uint32_t(salt) * 2891336453u + 1u;
  v = ((v >> ((v >> 28) + 4)) ^ v) * 277803737u;
  return float(((v >> 22) ^ v) & 0xFFFFFFu) / float(0xFFFFFFu);
}

void Edge(const Canvas& c, uint32_t rgb, float a) {
  c.draw->AddRect(c.min, c.max, Color(rgb, c.alpha * a), 0, 0, 1.0f * c.scale);
}

// Retro Arcade: a synthwave night, purple sky, a striped sun low on the right, a magenta grid
// scrolling toward the viewer, scanlines over it all.
void RetroArcade(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x140830, c.alpha * 0.96f), Color(0x2A0B4A, c.alpha * 0.96f),
                             Color(0x5A1060, c.alpha * 0.96f), Color(0x1E0A3A, c.alpha * 0.96f));
  d->PushClipRect(c.min, c.max, true);
  // Sun: a disc fading orange to pink, cut by gaps that widen toward the bottom.
  const ImVec2 sun(c.min.x + w * 0.70f, c.min.y + h * 0.78f);
  const float r = h * 0.62f;
  for (int i = 0; i < 24; ++i) {
    const float y0 = sun.y - r + 2 * r * float(i) / 24, y1 = sun.y - r + 2 * r * float(i + 1) / 24;
    const float mid = (y0 + y1) / 2 - sun.y;
    if (std::fabs(mid) > r) continue;
    const float half = std::sqrt(r * r - mid * mid);
    const float gap = mid > 0 ? (mid / r) * 3.5f * s : 0;
    d->AddRectFilled(ImVec2(sun.x - half, y0), ImVec2(sun.x + half, y1 - gap),
                     Color(Mix(0xFFD23F, 0xFF2E88, float(i) / 24), c.alpha * 0.9f));
  }
  // Grid floor from the horizon down, its lines scrolling toward the viewer.
  const float horizon = c.min.y + h * 0.66f;
  d->AddRectFilled(ImVec2(c.min.x, horizon), c.max, Color(0x12052A, c.alpha * 0.85f));
  const float scroll = std::fmod(float(c.time) * 0.6f, 1.0f);
  for (int i = 0; i < 6; ++i) {
    const float f = (float(i) + scroll) / 6, y = horizon + (c.max.y - horizon) * f * f;
    d->AddLine(ImVec2(c.min.x, y), ImVec2(c.max.x, y), Color(0xFF2E88, c.alpha * 0.55f), 1.0f * s);
  }
  const float vx = c.min.x + w * 0.70f;
  for (int i = -14; i <= 14; ++i)
    d->AddLine(ImVec2(vx + float(i) * 9 * s, horizon), ImVec2(vx + float(i) * 60 * s, c.max.y),
               Color(0xFF2E88, c.alpha * 0.45f), 1.0f * s);
  d->AddRectFilledMultiColor(ImVec2(c.min.x + w * 0.40f, horizon - 0.75f * s), ImVec2(c.max.x, horizon + 0.75f * s),
                             Color(0x2EF2FF, 0), Color(0x2EF2FF, c.alpha * 0.8f), Color(0x2EF2FF, c.alpha * 0.8f), Color(0x2EF2FF, 0));
  // Keep the text side readable: the sky's colour over the grid, fading out by the middle.
  d->AddRectFilledMultiColor(ImVec2(c.min.x, horizon - 2 * s), ImVec2(c.min.x + w * 0.62f, c.max.y), Color(0x140830, c.alpha * 0.92f),
                             Color(0x140830, 0), Color(0x140830, 0), Color(0x140830, c.alpha * 0.92f));
  // Scanlines.
  for (float y = c.min.y; y < c.max.y; y += 3 * s)
    d->AddLine(ImVec2(c.min.x, y), ImVec2(c.max.x, y), IM_COL32(0, 0, 0, int(40 * c.alpha)), 1.0f * s);
  d->PopClipRect();
  Edge(c, 0x2EF2FF, 0.35f);
}

// Neon: a dark wall with a glowing tube around the edge in the scorer's colour and a pink
// stroke on the right; the tubes flicker on as the card appears.
void Neon(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x07070F, c.alpha * 0.96f), Color(0x120A1E, c.alpha * 0.96f),
                             Color(0x0C0614, c.alpha * 0.96f), Color(0x05050A, c.alpha * 0.96f));
  // Faint brick courses.
  d->PushClipRect(c.min, c.max, true);
  for (int row = 0; row * 12 * s < h; ++row) {
    const float y = c.min.y + float(row) * 12 * s;
    d->AddLine(ImVec2(c.min.x, y), ImVec2(c.max.x, y), Color(0xFFFFFF, c.alpha * 0.03f), 1.0f * s);
    for (float x = c.min.x + (row % 2 ? 14 : 0) * s; x < c.max.x; x += 28 * s)
      d->AddLine(ImVec2(x, y), ImVec2(x, y + 12 * s), Color(0xFFFFFF, c.alpha * 0.03f), 1.0f * s);
  }
  d->PopClipRect();
  // Flicker: off, on, off, on in the first 0.6 s, then steady with a faint hum.
  const double t = c.time;
  float on = 1.0f;
  if (t < 0.6) on = (t < 0.08 || (t > 0.16 && t < 0.24) || (t > 0.30 && t < 0.34)) ? 0.15f : 1.0f;
  on *= 0.92f + 0.08f * float(std::sin(t * 31.0));
  const uint32_t tube = Mix(c.accent, 0xFFFFFF, 0.2f);
  const ImVec2 in0(c.min.x + 5 * s, c.min.y + 5 * s), in1(c.max.x - 5 * s, c.max.y - 7 * s);
  for (int i = 4; i >= 1; --i)
    d->AddRect(in0, in1, Color(tube, c.alpha * on * 0.07f), 6 * s, 0, float(i) * 3.0f * s);
  d->AddRect(in0, in1, Color(Mix(tube, 0xFFFFFF, 0.5f), c.alpha * on), 6 * s, 0, 1.6f * s);
  // A pink slash on the right.
  const ImVec2 p0(c.min.x + w * 0.62f, c.max.y - 14 * s), p1(c.min.x + w * 0.70f, c.min.y + 14 * s);
  for (int i = 4; i >= 1; --i) d->AddLine(p0, p1, Color(0xFF2E88, c.alpha * on * 0.08f), float(i) * 3.0f * s);
  d->AddLine(p0, p1, Color(0xFFB3D6, c.alpha * on), 1.6f * s);
}

// Frozen Pond: natural ice, dark on the left, with white cracks, snowbanks along the bottom
// right and a few flakes.
void FrozenPond(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x16304A, c.alpha * 0.96f), Color(0x5F8FB8, c.alpha * 0.96f),
                             Color(0x4A7CA6, c.alpha * 0.96f), Color(0x102438, c.alpha * 0.96f));
  d->AddRectFilledMultiColor(c.min, ImVec2(c.max.x, c.min.y + h * 0.5f), Color(0xFFFFFF, c.alpha * 0.08f),
                             Color(0xFFFFFF, c.alpha * 0.14f), Color(0xFFFFFF, 0), Color(0xFFFFFF, 0));
  d->PushClipRect(c.min, c.max, true);
  // Cracks: a few random walks that branch once.
  for (int k = 0; k < 7; ++k) {
    ImVec2 p(c.min.x + w * (0.55f + 0.42f * Hash(k, 1)), c.min.y + h * Hash(k, 2));
    float angle = 6.2832f * Hash(k, 3);
    for (int step = 0; step < 6; ++step) {
      angle += (Hash(k * 10 + step, 4) - 0.5f) * 1.4f;
      const float len = (6 + 10 * Hash(k * 10 + step, 5)) * s;
      const ImVec2 q(p.x + std::cos(angle) * len, p.y + std::sin(angle) * len);
      d->AddLine(p, q, Color(0xFFFFFF, c.alpha * 0.28f), 1.0f * s);
      if (step == 2) {
        const float b = angle + 0.9f;
        d->AddLine(q, ImVec2(q.x + std::cos(b) * 9 * s, q.y + std::sin(b) * 9 * s), Color(0xFFFFFF, c.alpha * 0.2f),
                   1.0f * s);
      }
      p = q;
    }
  }
  // Snowbanks: overlapping mounds along the bottom right.
  for (int i = 0; i < 9; ++i) {
    const float cx = c.min.x + w * (0.64f + 0.05f * float(i)), r = (9 + 7 * Hash(i, 6)) * s;
    d->AddCircleFilled(ImVec2(cx, c.max.y + r * 0.35f), r, Color(0xEAF4FF, c.alpha * 0.85f), 24);
  }
  // Flakes drifting down.
  for (int i = 0; i < 22; ++i) {
    const float fx = c.min.x + w * (0.58f + 0.42f * Hash(i, 7));
    const float fy = c.min.y + std::fmod(h * Hash(i, 8) + float(c.time) * (6 + 6 * Hash(i, 9)) * s, h);
    d->AddCircleFilled(ImVec2(fx, fy), (0.8f + 1.2f * Hash(i, 10)) * s, Color(0xFFFFFF, c.alpha * 0.7f), 8);
  }
  d->PopClipRect();
  Edge(c, 0xDDEEFF, 0.35f);
}

// Broadcast: a TV score-bug look, charcoal with a red wedge behind the badge, a red rule on
// top, a highlight sweeping across and a blinking "LIVE" in the corner.
void Broadcast(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x15181F, c.alpha * 0.96f), Color(0x2A303B, c.alpha * 0.96f),
                             Color(0x1D222B, c.alpha * 0.96f), Color(0x0E1015, c.alpha * 0.96f));
  d->PushClipRect(c.min, c.max, true);
  const float wedge = c.max.x - 92 * s;
  d->AddQuadFilled(ImVec2(wedge, c.min.y), ImVec2(c.max.x, c.min.y), c.max, ImVec2(wedge - 22 * s, c.max.y),
                   Color(0xC8102E, c.alpha * 0.9f));
  d->AddQuadFilled(ImVec2(wedge - 10 * s, c.min.y), ImVec2(wedge - 4 * s, c.min.y),
                   ImVec2(wedge - 26 * s, c.max.y), ImVec2(wedge - 32 * s, c.max.y), Color(0xFFFFFF, c.alpha * 0.85f));
  // Horizontal pinstripes.
  for (float y = c.min.y + 4 * s; y < c.max.y; y += 4 * s)
    d->AddLine(ImVec2(c.min.x, y), ImVec2(wedge - 32 * s, y), Color(0xFFFFFF, c.alpha * 0.025f), 1.0f * s);
  // Sweep: a soft bright band crossing every 2.5 s.
  const float sweep = c.min.x - 60 * s + (w + 120 * s) * std::fmod(float(c.time) / 2.5f, 1.0f);
  d->AddRectFilledMultiColor(ImVec2(sweep - 40 * s, c.min.y), ImVec2(sweep, c.max.y), Color(0xFFFFFF, 0),
                             Color(0xFFFFFF, c.alpha * 0.10f), Color(0xFFFFFF, c.alpha * 0.10f), Color(0xFFFFFF, 0));
  d->AddRectFilledMultiColor(ImVec2(sweep, c.min.y), ImVec2(sweep + 40 * s, c.max.y), Color(0xFFFFFF, c.alpha * 0.10f),
                             Color(0xFFFFFF, 0), Color(0xFFFFFF, 0), Color(0xFFFFFF, c.alpha * 0.10f));
  d->PopClipRect();
  d->AddRectFilled(c.min, ImVec2(c.max.x, c.min.y + 2 * s), Color(0xC8102E, c.alpha));
  // LIVE, bottom right, its dot blinking.
  if (c.font) {
    const float size = 9 * s;
    const ImVec2 ts = c.font->CalcTextSizeA(size, FLT_MAX, 0, "LIVE");
    const ImVec2 at(c.max.x - ts.x - 6 * s, c.max.y - ts.y - 4 * s);
    d->AddText(c.font, size, at, Color(0xFFFFFF, c.alpha), "LIVE");
    if (std::fmod(c.time, 1.0) < 0.6)
      d->AddCircleFilled(ImVec2(at.x - 5 * s, at.y + ts.y / 2), 2.5f * s, Color(0xFF3B3B, c.alpha), 12);
  }
  Edge(c, 0xFFFFFF, 0.18f);
}

// Zamboni: worn ice being resurfaced, a wet glossy band sweeping left to right and leaving
// fresh, smooth ice behind it.
void Zamboni(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  d->AddRectFilledMultiColor(c.min, c.max, Color(0x15283E, c.alpha * 0.96f), Color(0x5B87AD, c.alpha * 0.96f),
                             Color(0x4C7698, c.alpha * 0.96f), Color(0x0F1E30, c.alpha * 0.96f));
  d->PushClipRect(c.min, c.max, true);
  const float period = 4.0f;
  const float f = std::fmod(float(c.time), period) / period;
  const float edge = c.min.x + (w + 60 * s) * f - 30 * s;
  // Skate marks on the old ice, right of the machine.
  for (int i = 0; i < 26; ++i) {
    const float x0 = c.min.x + w * Hash(i, 11), y0 = c.min.y + h * Hash(i, 12);
    if (x0 < edge) continue;
    const float len = (18 + 30 * Hash(i, 13)) * s, tilt = (Hash(i, 14) - 0.5f) * 0.5f;
    d->AddLine(ImVec2(x0, y0), ImVec2(x0 + len, y0 + len * tilt), Color(0xFFFFFF, c.alpha * 0.16f), 1.0f * s);
  }
  // Fresh ice behind: a glossy sheen.
  d->AddRectFilledMultiColor(c.min, ImVec2(std::max(edge, c.min.x), c.max.y), Color(0xBFE3FF, c.alpha * 0.05f),
                             Color(0xBFE3FF, c.alpha * 0.16f), Color(0xBFE3FF, c.alpha * 0.10f),
                             Color(0xBFE3FF, c.alpha * 0.02f));
  // The wet band at the edge.
  d->AddRectFilledMultiColor(ImVec2(edge - 26 * s, c.min.y), ImVec2(edge, c.max.y), Color(0xFFFFFF, 0),
                             Color(0xFFFFFF, c.alpha * 0.18f), Color(0xFFFFFF, c.alpha * 0.18f), Color(0xFFFFFF, 0));
  d->AddLine(ImVec2(edge, c.min.y), ImVec2(edge, c.max.y), Color(0xFFFFFF, c.alpha * 0.5f), 1.5f * s);
  d->PopClipRect();
  Edge(c, 0xDDEEFF, 0.3f);
}

// Tournament Champion: royal purple into gold, light rays turning behind a gold cup on the right
// (a glint sweeping it, sparkles twinkling round it), confetti falling, a gold edge with a bright
// spot running round it.
// A triangle whose colour runs from `at` (colour ca) to the far edge b-c (colour cb): soft rays.
void GradientTriangle(ImDrawList* d, ImVec2 at, ImVec2 b, ImVec2 c, ImU32 ca, ImU32 cb) {
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  d->PrimReserve(3, 3);
  const ImDrawIdx i = ImDrawIdx(d->_VtxCurrentIdx);
  d->PrimWriteIdx(i);
  d->PrimWriteIdx(ImDrawIdx(i + 1));
  d->PrimWriteIdx(ImDrawIdx(i + 2));
  d->PrimWriteVtx(at, uv, ca);
  d->PrimWriteVtx(b, uv, cb);
  d->PrimWriteVtx(c, uv, cb);
}

// A disc fading from its centre colour to clear at radius (rx, ry): a glow.
void Glow(ImDrawList* d, ImVec2 at, float rx, float ry, uint32_t rgb, float alpha) {
  constexpr int kSides = 32;
  for (int i = 0; i < kSides; ++i) {
    const float a0 = 6.2832f * float(i) / kSides, a1 = 6.2832f * float(i + 1) / kSides;
    GradientTriangle(d, at, ImVec2(at.x + std::cos(a0) * rx, at.y + std::sin(a0) * ry),
                     ImVec2(at.x + std::cos(a1) * rx, at.y + std::sin(a1) * ry), Color(rgb, alpha), Color(rgb, 0));
  }
}

void TournamentChampion(const Canvas& c) {
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  auto* d = c.draw;
  // Deep purple to warm gold, the gold toward the cup.
  const bool left = c.HasFocus();
  const ImU32 cool = Color(0x150F2E, c.alpha * 0.96f), cool2 = Color(0x0E0A20, c.alpha * 0.96f);
  const ImU32 warm = Color(0x6A4C12, c.alpha * 0.96f), warm2 = Color(0x4A350C, c.alpha * 0.96f);
  d->AddRectFilledMultiColor(c.min, c.max, left ? warm : cool, left ? cool : warm, left ? cool2 : warm2,
                             left ? warm2 : cool2);
  d->PushClipRect(c.min, c.max, true);
  // The cup: on the right of the scorer card; in the focus (the lobby card's picture square).
  const ImVec2 cup = left ? ImVec2((c.focus_min.x + c.focus_max.x) / 2, (c.focus_min.y + c.focus_max.y) / 2 - 2 * s)
                          : ImVec2(c.min.x + w * 0.70f, c.min.y + h * 0.50f);
  const float u = left ? (c.focus_max.y - c.focus_min.y) / 74.0f : h / 74.0f;
  // A warm glow behind it, then rays turning slowly, each fading out from the cup.
  Glow(d, cup, 60 * u, 42 * u, 0xFFD36A, c.alpha * 0.30f);
  for (int i = 0; i < 12; ++i) {
    const float a = 6.2832f * float(i) / 12 + float(c.time) * 0.15f, spread = 0.10f, len = std::max(w, h) * 0.55f;
    GradientTriangle(d, cup, ImVec2(cup.x + std::cos(a - spread) * len, cup.y + std::sin(a - spread) * len),
                     ImVec2(cup.x + std::cos(a + spread) * len, cup.y + std::sin(a + spread) * len),
                     Color(0xFFE08A, c.alpha * 0.16f), Color(0xFFE08A, 0));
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
                                  : c.min.x + w * (0.56f + 0.44f * Hash(i, 15));
    const float fy = c.min.y - 6 * s + std::fmod(h * Hash(i, 16) + float(c.time) * (14 + 14 * Hash(i, 17)) * s, h + 12 * s);
    const float a = float(c.time) * (2 + 3 * Hash(i, 18)) + 6.2832f * Hash(i, 19);
    const float hw = 2.6f * s, hh = 1.2f * s * (0.3f + 0.7f * std::fabs(std::sin(a * 1.7f)));
    const float ca = std::cos(a), sa = std::sin(a);
    const auto pt = [&](float px, float py) { return ImVec2(fx + px * ca - py * sa, fy + px * sa + py * ca); };
    d->AddQuadFilled(pt(-hw, -hh), pt(hw, -hh), pt(hw, hh), pt(-hw, hh),
                     Color(kConfetti[i % 5], c.alpha * 0.9f));
  }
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

// Every background, by id. Append new ones; never rename or reuse an id.
// Challenges climb from a first evening's play to a season's.
constexpr Background kBackgrounds[] = {
    {"classic", "Classic", Classic, "", Stat::kNone, 0},
    {"frozen_pond", "Frozen Pond", FrozenPond, "Play 25 EASHL games", Stat::kGames, 25},
    {"retro_arcade", "Retro Arcade", RetroArcade, "Score 25 EASHL goals", Stat::kGoals, 25},
    {"neon", "Neon", Neon, "Get 50 EASHL assists", Stat::kAssists, 50},
    {"zamboni", "Zamboni", Zamboni, "Win 50 EASHL games", Stat::kWins, 50},
    {"broadcast", "Broadcast", Broadcast, "Reach 150 EASHL points", Stat::kPoints, 150},
    {"tournament_champion", "Tournament Champion", TournamentChampion, "Win a RinkSide tournament",
     Stat::kGranted, 1},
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
  if (b.stat == Stat::kGranted) return false;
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
