// Drawing helpers the card backgrounds share (online/client/ui/nhl_scorer_backgrounds.cpp, the challenge ones;
// online/client/ui/nhl_card_drops_*.cpp, the ones redeemed at random in the launcher).
//
// Everything is ImGui shapes: no textures, few vertices (keep a background under 4000, see
// nhl_scorer_backgrounds.h). tools/content/card_previews draws them all to pictures on any machine.
#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>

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

// A filled ellipse; `segments` points round it.
inline void Ellipse(ImDrawList* d, ImVec2 at, float rx, float ry, ImU32 col, int segments = 32) {
  ImVec2 pts[64];
  segments = std::clamp(segments, 8, 64);
  for (int i = 0; i < segments; ++i) {
    const float a = 6.2832f * float(i) / float(segments);
    pts[i] = ImVec2(at.x + std::cos(a) * rx, at.y + std::sin(a) * ry);
  }
  d->AddConvexPolyFilled(pts, segments, col);
}

// A four-point sparkle of half-size `r` (Y2K stars, glints).
inline void Sparkle(ImDrawList* d, ImVec2 p, float r, ImU32 col) {
  if (r <= 0.2f) return;
  d->AddQuadFilled(ImVec2(p.x, p.y - r), ImVec2(p.x + r * 0.22f, p.y), ImVec2(p.x, p.y + r), ImVec2(p.x - r * 0.22f, p.y), col);
  d->AddQuadFilled(ImVec2(p.x - r, p.y), ImVec2(p.x, p.y - r * 0.22f), ImVec2(p.x + r, p.y), ImVec2(p.x, p.y + r * 0.22f), col);
}

// An ellipse's outline from angle a0 to a1, `seg` straight pieces (one polyline: few vertices).
inline void Arc(ImDrawList* d, ImVec2 at, float rx, float ry, float a0, float a1, ImU32 col, float thick, int seg = 24) {
  ImVec2 pts[65];
  seg = std::clamp(seg, 2, 64);
  for (int i = 0; i <= seg; ++i) {
    const float a = a0 + (a1 - a0) * float(i) / float(seg);
    pts[i] = ImVec2(at.x + std::cos(a) * rx, at.y + std::sin(a) * ry);
  }
  d->AddPolyline(pts, seg + 1, col, 0, thick);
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

// A filled outline of any simple shape, whichever way round its points go (ImGui's own wants one way).
inline void FillShape(ImDrawList* d, ImVec2* pts, int n, ImU32 col) {
  float area = 0;
  for (int i = 0; i < n; ++i) area += pts[i].x * pts[(i + 1) % n].y - pts[(i + 1) % n].x * pts[i].y;
  if (area < 0) std::reverse(pts, pts + n);
  d->AddConcavePolyFilled(pts, n, col);
}

// A target: concentric rings from radius r inward, alternating `a` and `b`.
inline void Target(ImDrawList* d, ImVec2 p, float r, int rings, ImU32 a, ImU32 b) {
  for (int i = 0; i < rings; ++i) d->AddCircleFilled(p, r * (1 - float(i) / float(rings)), i % 2 ? b : a, 24);
}

// A five-point star of outer radius r, turned by `turn`.
inline void Star5(ImDrawList* d, ImVec2 p, float r, float turn, ImU32 col) {
  if (r <= 0.3f) return;
  ImVec2 pts[10];
  for (int k = 0; k < 10; ++k) {
    const float an = -1.5708f + turn + 3.14159f * float(k) / 5, rr = (k % 2 ? 0.42f : 1.0f) * r;
    pts[k] = ImVec2(p.x + std::cos(an) * rr, p.y + std::sin(an) * rr);
  }
  d->AddConcavePolyFilled(pts, 10, col);
}

// A spiral curl of outer radius r, `turns` turns, starting at angle a0.
inline void Curl(ImDrawList* d, ImVec2 p, float r, float turns, float a0, ImU32 col, float thick) {
  constexpr int kPts = 28;
  ImVec2 pts[kPts];
  for (int k = 0; k < kPts; ++k) {
    const float f = float(k) / float(kPts - 1), an = a0 + f * turns * 6.2832f, rr = r * (1 - 0.85f * f);
    pts[k] = ImVec2(p.x + std::cos(an) * rr, p.y + std::sin(an) * rr);
  }
  d->AddPolyline(pts, kPts, col, 0, thick);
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

  void Sky(uint32_t top, uint32_t bottom) const { VGradient(d, c.min, c.max, C(top, 0.98f), C(bottom, 0.98f)); }
  void Sky(uint32_t top, uint32_t mid, uint32_t bottom, float at = 0.5f) const {
    const float y = c.min.y + (c.max.y - c.min.y) * at;
    VGradient(d, c.min, ImVec2(c.max.x, y), C(top, 0.98f), C(mid, 0.98f));
    VGradient(d, ImVec2(c.min.x, y), c.max, C(mid, 0.98f), C(bottom, 0.98f));
  }
  // The card from height y down to y2 (the bottom by default).
  void Floor(float y, uint32_t top, uint32_t bottom, float a = 1.0f, float y2 = 60) const {
    VGradient(d, ImVec2(c.min.x, st.cy + y * u), ImVec2(c.max.x, std::min(c.max.y, st.cy + y2 * u)), C(top, a), C(bottom, a));
  }
  void Oval(float x, float y, float rx, float ry, uint32_t rgb, float a = 1.0f, int seg = 20) const {
    Ellipse(d, P(x, y), rx * u, ry * u, C(rgb, a), seg);
  }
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
  void Frame(float x0, float y0, float x1, float y1, uint32_t rgb, float a, float thick, float round = 0) const {
    d->AddRect(P(x0, y0), P(x1, y1), C(rgb, a), round * u, 0, thick * u);
  }
  void Line(float x0, float y0, float x1, float y1, uint32_t rgb, float a = 1.0f, float thick = 1.0f) const {
    d->AddLine(P(x0, y0), P(x1, y1), C(rgb, a), thick * u);
  }
  void Tri(ImVec2 a, ImVec2 b, ImVec2 e, uint32_t rgb, float al = 1.0f) const {
    d->AddTriangleFilled(P(a.x, a.y), P(b.x, b.y), P(e.x, e.y), C(rgb, al));
  }
  // A filled outline (any simple shape), in scene units.
  void Shape(std::initializer_list<ImVec2> pts, uint32_t rgb, float a = 1.0f) const {
    ImVec2 out[40];
    int n = 0;
    for (const ImVec2& p : pts)
      if (n < 40) out[n++] = P(p.x, p.y);
    FillShape(d, out, n, C(rgb, a));
  }
  // The same, moved to (x, y), scaled, turned; flip -1 mirrors it.
  void ShapeAt(std::initializer_list<ImVec2> pts, float x, float y, float scale, float turn, float flip, uint32_t rgb,
               float a = 1.0f) const {
    ImVec2 out[40];
    int n = 0;
    const float cs = std::cos(turn), sn = std::sin(turn);
    for (const ImVec2& p : pts)
      if (n < 40) {
        const float px = p.x * scale * flip, py = p.y * scale;
        out[n++] = P(x + px * cs - py * sn, y + px * sn + py * cs);
      }
    FillShape(d, out, n, C(rgb, a));
  }
  // A thick smooth curve through a cubic Bezier's points.
  void Curve(ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, uint32_t rgb, float a, float thick, int seg = 14) const {
    d->AddBezierCubic(P(p0.x, p0.y), P(p1.x, p1.y), P(p2.x, p2.y), P(p3.x, p3.y), C(rgb, a), thick * u, seg);
  }
  void Ring(float x, float y, float rx, float ry, float a0, float a1, uint32_t rgb, float a, float thick, int seg = 16) const {
    Arc(d, P(x, y), rx * u, ry * u, a0, a1, C(rgb, a), thick * u, seg);
  }
  void Twinkle(float x, float y, float r, uint32_t rgb, float a = 1.0f) const { Sparkle(d, P(x, y), r * u, C(rgb, a)); }
  // `n` stars over the whole card down to height y, twinkling.
  void Stars(int n, float y, uint32_t rgb = 0xFFFFFF) const {
    for (int i = 0; i < n; ++i) {
      const float a = 0.35f + 0.45f * std::sin(t * (1.2f + 2 * Hash(i, 301)) + 6.28f * Hash(i, 302));
      Dot(Left() + (Right() - Left()) * Hash(i, 303), -37 + (y + 37) * Hash(i, 304), 0.35f + 0.7f * Hash(i, 305), rgb,
          std::max(a, 0.05f), 6);
    }
  }
  // Water, hills, dunes: everything below a wavy line at height y, `top` at the line to `bottom` at y2.
  // `amp` high, `len` units a wave, sliding `speed` units a second.
  void Wave(float y, float amp, float len, float speed, uint32_t top, uint32_t bottom, float a = 1.0f, float y2 = 37,
            float phase = 0) const {
    const float step = 8, x0 = Left();
    const auto at = [&](float x) {
      const float p = (x + speed * t) * 6.2832f / len + phase;
      return y + amp * (0.75f * std::sin(p) + 0.25f * std::sin(p * 2.3f + 1));
    };
    const ImU32 ca = C(top, a), cb = C(bottom, a);
    for (float x = x0; x < Right(); x += step)
      GradientQuad(d, P(x, at(x)), P(x + step, at(x + step)), P(x + step, y2), P(x, y2), ca, ca, cb, cb);
  }
  // The i-th of a shower falling from the top to the bottom over the scenery (snow, petals, slices):
  // where it is now. `speed` units a second, `sway` to the sides.
  ImVec2 Falling(int i, float speed, float sway, int salt = 400) const {
    const float v = speed * (0.6f + 0.8f * Hash(i, salt)), y = std::fmod(90 * Hash(i, salt + 1) + v * t, 90.0f) - 45;
    return ImVec2(Across(Hash(i, salt + 2)) + sway * std::sin(t * (0.8f + Hash(i, salt + 3)) + 6.28f * Hash(i, salt + 4)), y);
  }
  // A cartoon eye: white, a pupil looking toward (lx, ly), a glint; it blinks now and then.
  void Eye(float x, float y, float r, float lx = 0, float ly = 0, uint32_t pupil = 0x14141C) const {
    if (std::fmod(t + x * 0.13f, 3.7f) > 3.55f) {
      Line(x - r, y, x + r, y, pupil, 1, r * 0.35f);
      return;
    }
    Dot(x, y, r, 0xFFFFFF, 1, 14);
    Dot(x + lx * r * 0.4f, y + ly * r * 0.4f, r * 0.58f, pupil, 1, 12);
    Dot(x + lx * r * 0.4f - r * 0.18f, y + ly * r * 0.4f - r * 0.22f, r * 0.2f, 0xFFFFFF, 1, 8);
  }
  void Cloud(float x, float y, float k, uint32_t rgb, float a = 1.0f) const {
    Oval(x, y, 13 * k, 4.5f * k, rgb, a, 18);
    Dot(x - 5 * k, y - 3 * k, 5 * k, rgb, a, 14);
    Dot(x + 3 * k, y - 5 * k, 6.5f * k, rgb, a, 14);
  }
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

// A sprite of characters, one per pixel, `px` units each, its top-left at (x, y); runs of a colour are one box.
template <size_t N, typename Palette>
inline void Sprite(const Scene& s, const char* const (&rows)[N], float x, float y, float px, const Palette& colour) {
  for (size_t r = 0; r < N; ++r)
    for (int i = 0; rows[r][i];) {
      const char ch = rows[r][i];
      int e = i;
      while (rows[r][e] == ch) ++e;
      if (ch != '.') s.Box(x + float(i) * px, y + float(r) * px, x + float(e) * px + 0.05f, y + float(r + 1) * px + 0.05f, colour(ch));
      i = e;
    }
}

// Back and forth between -1 and 1 at a steady speed.
inline float PingPong(float v) {
  v = std::fmod(v, 4.0f);
  return v < 2 ? v - 1 : 3 - v;
}

}  // namespace nhl::ui::scorer_backgrounds
