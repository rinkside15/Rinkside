// What the card backgrounds draw over their pictures with (online/client/ui/nhl_card_art.cpp; Piracy Screen in
// nhl_scorer_backgrounds.cpp): where things go on a card, soft light, particles, the dark behind the text.
// ImGui shapes, few vertices (keep a background under 4000, see nhl_scorer_backgrounds.h).
#pragma once

#include <algorithm>
#include <cmath>

#include "online/client/ui/nhl_scorer_backgrounds.h"

namespace nhl::ui::scorer_backgrounds {

// A repeatable pseudo-random number in 0..1 for (i, salt): confetti, cracks, flakes.
inline float Hash(int i, int salt) {
  uint32_t v = uint32_t(i) * 747796405u + uint32_t(salt) * 2891336453u + 1u;
  v = ((v >> ((v >> 28) + 4)) ^ v) * 277803737u;
  return float(((v >> 22) ^ v) & 0xFFFFFFu) / float(0xFFFFFFu);
}

inline void Edge(const Canvas& c, uint32_t rgb, float a) {
  c.draw->AddRect(c.min, c.max, Color(rgb, c.alpha * a), 0, 0, 1.0f * c.scale);
}

// A triangle whose colour runs from `at` (colour ca) to the far edge b-c (colour cb): soft rays.
inline void GradientTriangle(ImDrawList* d, ImVec2 at, ImVec2 b, ImVec2 c, ImU32 ca, ImU32 cb) {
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
inline void Glow(ImDrawList* d, ImVec2 at, float rx, float ry, uint32_t rgb, float alpha) {
  constexpr int kSides = 32;
  for (int i = 0; i < kSides; ++i) {
    const float a0 = 6.2832f * float(i) / kSides, a1 = 6.2832f * float(i + 1) / kSides;
    GradientTriangle(d, at, ImVec2(at.x + std::cos(a0) * rx, at.y + std::sin(a0) * ry),
                     ImVec2(at.x + std::cos(a1) * rx, at.y + std::sin(a1) * ry), Color(rgb, alpha), Color(rgb, 0));
  }
}

// Where a background's scenery goes: the right of the scorer card (behind the level badge, the
// text fading out over it), or round the focus (the lobby card's picture square, the text to its
// right). x0..x1 across, the scenery's unit `u` (1 for the 74-pixel-high body at 1080p).
// fx: where the scenery's main object goes, in the part the level badge leaves showing (the focus's
// centre on a lobby card).
struct Stage {
  float x0, x1, cx, cy, u, fx;
};
inline Stage StageOf(const Canvas& c) {
  const float w = c.max.x - c.min.x, h = c.max.y - c.min.y;
  if (c.bare) {
    const float mid = c.min.x + w * 0.5f;
    return {c.min.x, c.max.x, mid, c.min.y + h * 0.5f, h / 74.0f, mid};
  }
  if (c.HasFocus()) {
    const float fw = c.focus_max.x - c.focus_min.x;
    return {c.focus_min.x - fw * 0.35f, c.focus_max.x + fw * 0.35f, (c.focus_min.x + c.focus_max.x) / 2,
            (c.focus_min.y + c.focus_max.y) / 2, (c.focus_max.y - c.focus_min.y) / 74.0f, (c.focus_min.x + c.focus_max.x) / 2};
  }
  return {c.min.x + w * 0.56f, c.max.x, c.min.x + w * 0.74f, c.min.y + h * 0.5f, h / 74.0f, c.min.x + w * 0.665f};
}

// Darkens where the white text goes, in `rgb` at `a`: the left of the scorer card fading out by
// two thirds; on a card with a focus, everything right of it.
inline void Scrim(const Canvas& c, uint32_t rgb, float a) {
  if (c.bare) return;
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

// A four-point sparkle of half-size `r` (Y2K stars, glints).
inline void Sparkle(ImDrawList* d, ImVec2 p, float r, ImU32 col) {
  if (r <= 0.2f) return;
  d->AddQuadFilled(ImVec2(p.x, p.y - r), ImVec2(p.x + r * 0.22f, p.y), ImVec2(p.x, p.y + r), ImVec2(p.x - r * 0.22f, p.y), col);
  d->AddQuadFilled(ImVec2(p.x - r, p.y), ImVec2(p.x, p.y - r * 0.22f), ImVec2(p.x + r, p.y), ImVec2(p.x, p.y + r * 0.22f), col);
}

// A rectangle from `top` colour at its top edge to `bottom` at its bottom edge.
inline void VGradient(ImDrawList* d, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom) {
  d->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
}

// Any four corners, each with its colour (a slanted or curved strip that fades).
inline void GradientQuad(ImDrawList* d, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 e, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 ce) {
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  d->PrimReserve(6, 4);
  const ImDrawIdx i = ImDrawIdx(d->_VtxCurrentIdx);
  for (const int k : {0, 1, 2, 0, 2, 3}) d->PrimWriteIdx(ImDrawIdx(i + k));
  d->PrimWriteVtx(a, uv, ca);
  d->PrimWriteVtx(b, uv, cb);
  d->PrimWriteVtx(c, uv, cc);
  d->PrimWriteVtx(e, uv, ce);
}

// A background being drawn, in scene units: (0, 0) is the middle of the centrepiece's place, y runs
// -37 (top) .. 37 (bottom), x as far as the card goes (Left() .. Right()). Fills are flat (FlatFills)
// and clipped to the card while it lives.
struct Scene {
  const Canvas& c;
  ImDrawList* d;
  Stage st;
  float t, u;
  FlatFills flat;
  explicit Scene(const Canvas& canvas)
      : c(canvas), d(canvas.draw), st(StageOf(canvas)), t(float(canvas.time)), u(st.u), flat(canvas.draw) {
    d->PushClipRect(c.min, c.max, true);
  }
  ~Scene() { d->PopClipRect(); }
  Scene(const Scene&) = delete;
  Scene& operator=(const Scene&) = delete;

  ImVec2 P(float x, float y) const { return ImVec2(st.fx + x * u, st.cy + y * u); }
  float Left() const { return (c.min.x - st.fx) / u; }
  float Right() const { return (c.max.x - st.fx) / u; }
  // Where scattered things go: the scenery's part of the card, 0..1 across.
  float Across(float f) const { return (st.x0 + (st.x1 - st.x0) * f - st.fx) / u; }
  ImU32 C(uint32_t rgb, float a = 1.0f) const { return Color(rgb, c.alpha * a); }

  // An oval turned by `turn` radians.
  void Tilted(float x, float y, float rx, float ry, float turn, uint32_t rgb, float a = 1.0f, int seg = 18) const {
    ImVec2 pts[40];
    seg = std::clamp(seg, 6, 40);
    const float cs = std::cos(turn), sn = std::sin(turn);
    for (int i = 0; i < seg; ++i) {
      const float an = 6.2832f * float(i) / float(seg), px = std::cos(an) * rx, py = std::sin(an) * ry;
      pts[i] = P(x + px * cs - py * sn, y + px * sn + py * cs);
    }
    d->AddConvexPolyFilled(pts, seg, C(rgb, a));
  }
  void Dot(float x, float y, float r, uint32_t rgb, float a = 1.0f, int seg = 12) const {
    d->AddCircleFilled(P(x, y), r * u, C(rgb, a), seg);
  }
  void Circle(float x, float y, float r, uint32_t rgb, float a, float thick, int seg = 24) const {
    d->AddCircle(P(x, y), r * u, C(rgb, a), seg, thick * u);
  }
  void Bloom(float x, float y, float rx, float ry, uint32_t rgb, float a) const { Glow(d, P(x, y), rx * u, ry * u, rgb, c.alpha * a); }
  void Box(float x0, float y0, float x1, float y1, uint32_t rgb, float a = 1.0f, float round = 0) const {
    d->AddRectFilled(P(x0, y0), P(x1, y1), C(rgb, a), round * u);
  }
  void Fade(float x0, float y0, float x1, float y1, uint32_t top, uint32_t bottom, float a = 1.0f, float b = 1.0f) const {
    VGradient(d, P(x0, y0), P(x1, y1), C(top, a), C(bottom, b));
  }
  void Line(float x0, float y0, float x1, float y1, uint32_t rgb, float a = 1.0f, float thick = 1.0f) const {
    d->AddLine(P(x0, y0), P(x1, y1), C(rgb, a), thick * u);
  }
  void Tri(ImVec2 a, ImVec2 b, ImVec2 e, uint32_t rgb, float al = 1.0f) const {
    d->AddTriangleFilled(P(a.x, a.y), P(b.x, b.y), P(e.x, e.y), C(rgb, al));
  }
  void Twinkle(float x, float y, float r, uint32_t rgb, float a = 1.0f) const { Sparkle(d, P(x, y), r * u, C(rgb, a)); }
  // Lettering `size` units high, centred on (x, y).
  void Text(const char* text, float x, float y, float size, uint32_t rgb, float a = 1.0f) const {
    if (!c.font) return;
    const ImVec2 ts = c.font->CalcTextSizeA(size * u, FLT_MAX, 0, text), p = P(x, y);
    d->AddText(c.font, size * u, ImVec2(p.x - ts.x / 2, p.y - ts.y / 2), C(rgb, a), text);
  }
  // The last touches: the text's side darkened, a line round the card.
  void Finish(uint32_t scrim, float a, uint32_t edge, float edge_a = 0.5f) const {
    Scrim(c, scrim, a);
    Edge(c, edge, edge_a);
  }
};

}  // namespace nhl::ui::scorer_backgrounds
