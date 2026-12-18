#include "online/client/ui/nhl_scorer_backgrounds.h"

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

// --- Helpers for the backgrounds below ---------------------------------------------------------

// Where a background's scenery goes: the right of the scorer card (behind the level badge, the
// text fading out over it), or round the focus (the lobby card's picture square, the text to its
// right). x0..x1 across, the scenery's unit `u` (1 for the 74-pixel-high body at 1080p).
// fx: where the scenery's main object goes, in the part the level badge leaves showing (the focus's
// centre on a lobby card).
struct Stage {
  float x0, x1, cx, cy, u, fx;
};
Stage StageOf(const Canvas& c) {
  const float w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  if (c.HasFocus()) {
    const float fw = c.focus_max.x - c.focus_min.x;
    return {c.focus_min.x - fw * 0.35f, c.focus_max.x + fw * 0.35f, (c.focus_min.x + c.focus_max.x) / 2,
            (c.focus_min.y + c.focus_max.y) / 2, (c.focus_max.y - c.focus_min.y) / 74.0f, (c.focus_min.x + c.focus_max.x) / 2};
  }
  return {c.min.x + w * 0.56f, c.max.x, c.min.x + w * 0.74f, c.min.y + h * 0.5f, h / 74.0f, c.min.x + w * 0.665f};
}

// Darkens where the white text goes, in `rgb` at `a`: the left of the scorer card fading out by
// two thirds; on a card with a focus, everything right of it.
void Scrim(const Canvas& c, uint32_t rgb, float a) {
  const float w = c.max.x - c.min.x, s = c.scale;
  const ImU32 on = Color(rgb, c.alpha * a), off = Color(rgb, 0);
  if (c.HasFocus()) {
    const float x = c.focus_max.x + 6 * s, fade = 36 * s;
    c.draw->AddRectFilledMultiColor(ImVec2(x, c.min.y), ImVec2(x + fade, c.max.y), off, on, on, off);
    c.draw->AddRectFilled(ImVec2(x + fade, c.min.y), c.max, on);
    return;
  }
  const float solid = c.min.x + w * 0.42f, end = c.min.x + w * 0.68f;
  c.draw->AddRectFilled(c.min, ImVec2(solid, c.max.y), on);
  c.draw->AddRectFilledMultiColor(ImVec2(solid, c.min.y), ImVec2(end, c.max.y), on, off, off, on);
}

// Fills without ImGui's anti-aliased fringe while a background draws (it doubles every shape's
// vertices; the card's edges hide the steps). The game's ImGui has 16-bit indices and no vertex
// offsets, so one draw list holds at most 65535 vertices: the lobby draws a background per player.
struct FlatFills {
  ImDrawList* d;
  ImDrawListFlags was;
  explicit FlatFills(ImDrawList* list) : d(list), was(list->Flags) { d->Flags &= ~ImDrawListFlags_AntiAliasedFill; }
  ~FlatFills() { d->Flags = was; }
};

// A filled ellipse; `segments` points round it.
void Ellipse(ImDrawList* d, ImVec2 at, float rx, float ry, ImU32 col, int segments = 32) {
  ImVec2 pts[64];
  segments = std::clamp(segments, 8, 64);
  for (int i = 0; i < segments; ++i) {
    const float a = 6.2832f * float(i) / float(segments);
    pts[i] = ImVec2(at.x + std::cos(a) * rx, at.y + std::sin(a) * ry);
  }
  d->AddConvexPolyFilled(pts, segments, col);
}

// A four-point sparkle of half-size `r` (Y2K stars, glints).
void Sparkle(ImDrawList* d, ImVec2 p, float r, ImU32 col) {
  if (r <= 0.2f) return;
  d->AddQuadFilled(ImVec2(p.x, p.y - r), ImVec2(p.x + r * 0.22f, p.y), ImVec2(p.x, p.y + r), ImVec2(p.x - r * 0.22f, p.y), col);
  d->AddQuadFilled(ImVec2(p.x - r, p.y), ImVec2(p.x, p.y - r * 0.22f), ImVec2(p.x + r, p.y), ImVec2(p.x, p.y + r * 0.22f), col);
}

// An ellipse's outline from angle a0 to a1, `seg` straight pieces (one polyline: few vertices).
void Arc(ImDrawList* d, ImVec2 at, float rx, float ry, float a0, float a1, ImU32 col, float thick, int seg = 24) {
  ImVec2 pts[65];
  seg = std::clamp(seg, 2, 64);
  for (int i = 0; i <= seg; ++i) {
    const float a = a0 + (a1 - a0) * float(i) / float(seg);
    pts[i] = ImVec2(at.x + std::cos(a) * rx, at.y + std::sin(a) * ry);
  }
  d->AddPolyline(pts, seg + 1, col, 0, thick);
}

// A rectangle from `top` colour at its top edge to `bottom` at its bottom edge.
void VGradient(ImDrawList* d, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom) {
  d->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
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

// A target: concentric rings from radius r inward, alternating `a` and `b`.
void Target(ImDrawList* d, ImVec2 p, float r, int rings, ImU32 a, ImU32 b) {
  for (int i = 0; i < rings; ++i) d->AddCircleFilled(p, r * (1 - float(i) / float(rings)), i % 2 ? b : a, 24);
}

// A five-point star of outer radius r, turned by `turn`.
void Star5(ImDrawList* d, ImVec2 p, float r, float turn, ImU32 col) {
  if (r <= 0.3f) return;
  ImVec2 pts[10];
  for (int k = 0; k < 10; ++k) {
    const float an = -1.5708f + turn + 3.14159f * float(k) / 5, rr = (k % 2 ? 0.42f : 1.0f) * r;
    pts[k] = ImVec2(p.x + std::cos(an) * rr, p.y + std::sin(an) * rr);
  }
  d->AddConcavePolyFilled(pts, 10, col);
}

// A spiral curl of outer radius r, `turns` turns, starting at angle a0.
void Curl(ImDrawList* d, ImVec2 p, float r, float turns, float a0, ImU32 col, float thick) {
  constexpr int kPts = 28;
  ImVec2 pts[kPts];
  for (int k = 0; k < kPts; ++k) {
    const float f = float(k) / float(kPts - 1), an = a0 + f * turns * 6.2832f, rr = r * (1 - 0.85f * f);
    pts[k] = ImVec2(p.x + std::cos(an) * rr, p.y + std::sin(an) * rr);
  }
  d->AddPolyline(pts, kPts, col, 0, thick);
}

// Frutiger Metro, after the late-2000s vector wallpapers and music ads the name now means (not
// the phone tiles): hot magenta with sunburst rays turning, black-and-white target circles
// pulsing, a halftone of dots, white curls, stars, a black city skyline with paint splatter
// dripping off it, music notes floating up.
void FrutigerMetro(const Canvas& c) {
  const FlatFills flat(c.draw);
  const float s = c.scale, w = c.max.x - c.min.x, h = c.max.y - c.min.y;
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
  // The skyline: black towers along the bottom, a splatter on it dripping down.
  for (int i = 0; i < 16; ++i) {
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
    const float f0 = -1 + 2 * float(i) / kSlices, f1 = -1 + 2 * float(i + 1) / kSlices, fm = (f0 + f1) / 2;
    const float wob = 1 + 0.10f * std::sin(fm * 4.0f + t * 2.2f + seed) + 0.05f * std::sin(fm * 9.0f - t * 3.1f + seed);
    const float half = r * std::sqrt(std::max(0.0f, 1 - fm * fm)) * wob;
    if (half < 0.5f) continue;
    const float shift = 0.12f * r * std::sin(fm * 3.0f + t * 1.5f + seed);
    const ImVec2 a(at.x - half + shift, at.y + f0 * r), b(at.x + half + shift, at.y + f1 * r + 0.6f);
    const uint32_t top = Chrome(f0), bottom = Chrome(f1);
    const uint32_t edge_top = Mix(top, tint, 0.45f), edge_bottom = Mix(bottom, tint, 0.45f);
    const float mid = (a.x + b.x) / 2;
    d->AddRectFilledMultiColor(a, ImVec2(mid, b.y), Color(edge_top, c.alpha), Color(top, c.alpha), Color(bottom, c.alpha),
                               Color(edge_bottom, c.alpha));
    d->AddRectFilledMultiColor(ImVec2(mid, a.y), b, Color(top, c.alpha), Color(edge_top, c.alpha),
                               Color(edge_bottom, c.alpha), Color(bottom, c.alpha));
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
  constexpr int kSlices = 16;
  const float drift = std::fmod(t * 0.25f, 1.0f);
  for (int i = 0; i < kSlices; ++i) {
    const float f0 = float(i) / kSlices, f1 = float(i + 1) / kSlices;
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
  const float step = std::max(6 * s, 2.0f);
  for (int band = 0; band < 2; ++band) {
    for (float x = c.min.x; x < c.max.x; x += step) {
      const float xn = (x - c.min.x) / w;
      const float foot = c.min.y + h * (band == 0 ? 0.66f : 0.42f) +
                         std::sin(xn * (6 + 3 * float(band)) + t * (0.5f + 0.2f * float(band))) * 8 * u +
                         std::sin(xn * 17 - t * 1.0f) * 2.5f * u;
      const float tall = (34 + 16 * std::sin(xn * 9 + t * 0.8f + float(band))) * u;
      const float close = std::clamp(1.0f - std::fabs(x - st.fx) / std::max(st.x1 - st.x0, 1.0f), 0.0f, 1.0f);
      const float rays = 0.55f + 0.45f * (0.5f + 0.5f * std::sin(xn * 140 + 3 * std::sin(xn * 17 + t * 0.5f) + t * 0.8f));
      const float al = c.alpha * (0.22f + 0.70f * close) * rays * (band == 0 ? 1.0f : 0.6f);
      const float top = foot - tall, mid = foot - tall * 0.45f, lip = foot - 2.0f * u;
      const ImU32 violet0 = Color(0xA45CFF, 0), violet = Color(0x7A7CFF, al * 0.35f), green = Color(0x3DFF8A, al * 0.8f);
      const ImU32 lime = Color(0xDDFF9A, al), glow = Color(0x3DFF8A, al * 0.35f), none = Color(0x3DFF8A, 0);
      d->AddRectFilledMultiColor(ImVec2(x, top), ImVec2(x + step, mid), violet0, violet0, violet, violet);
      d->AddRectFilledMultiColor(ImVec2(x, mid), ImVec2(x + step, lip), violet, violet, green, green);
      d->AddRectFilledMultiColor(ImVec2(x, lip), ImVec2(x + step, foot), lime, lime, lime, lime);
      d->AddRectFilledMultiColor(ImVec2(x, foot), ImVec2(x + step, foot + 4 * u), glow, glow, none, none);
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
  const float rail = c.min.y + h * 0.44f;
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
    const float gw = focus ? (c.focus_max.x - c.focus_min.x) * 0.48f : 34 * u, top = c.min.y + h * 0.66f;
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
  u *= 1.7f;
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
    const float size = h * 0.9f;
    const ImVec2 ts = c.font->CalcTextSizeA(size, FLT_MAX, 0, "GOAL");
    d->AddText(c.font, size, ImVec2(st.fx - ts.x / 2 - 60 * u, c.min.y + (h - ts.y) / 2), Color(0xFF3030, c.alpha * (0.04f + 0.12f * facing)),
               "GOAL");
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
  Scrim(c, 0x000000, 0.55f);
  d->PopClipRect();
  Edge(c, 0x8A1010, 0.5f);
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
    // The internet's own looks, for climbing the player level.
    {"frutiger_aero", "Frutiger Aero", FrutigerAero, "Reach player level 10", Stat::kLevel, 10},
    {"frutiger_metro", "Frutiger Metro", FrutigerMetro, "Reach player level 20", Stat::kLevel, 20},
    {"y2k_chrome", "Y2K Chrome", Y2kChrome, "Reach player level 35", Stat::kLevel, 35},
    {"vaporwave", "Vaporwave", Vaporwave, "Reach player level 50", Stat::kLevel, 50},
    {"northern_lights", "Northern Lights", NorthernLights, "Play 100 EASHL games", Stat::kGames, 100},
    {"goal_light", "Goal Light", GoalLight, "Score 100 EASHL goals", Stat::kGoals, 100},
    // Secret: not listed anywhere until unlocked (online/client/profile/konami.h).
    {"piracy_screen", "Piracy Screen", PiracyScreen, "", Stat::kSecret, 1},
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
  if (b.stat == Stat::kGranted || b.stat == Stat::kSecret) return false;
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
