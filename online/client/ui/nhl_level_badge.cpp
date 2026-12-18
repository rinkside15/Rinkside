#include "online/client/ui/nhl_level_badge.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>

#include <rex/logging.h>

namespace nhl::ui::level_badge {
namespace {

constexpr Tier kTiers[] = {
    {"BRONZE", 1, 19, 0xE8B48C, 0xB8743F, 0x5E3418, 0x2A1C14, 0x120B06, 0xFFFFFF},
    {"SILVER", 20, 39, 0xF4F7FA, 0xB6C0CB, 0x5B6673, 0x1E2733, 0x0C1118, 0xFFFFFF},
    {"GOLD", 40, 59, 0xFFE89A, 0xE3AD35, 0x7A5410, 0x2B2110, 0x110C04, 0xFFF3C9},
    {"PLATINUM", 60, 79, 0xDFFFF8, 0x78D2C4, 0x22706B, 0x0F2A2C, 0x051214, 0xFFFFFF},
    {"DIAMOND", 80, 99, 0xEEF4FF, 0x93B6FF, 0x4C3FC8, 0x1A1848, 0x08071E, 0xFFFFFF},
    {"LEGEND", 100, 100, 0xFFE7A6, 0xF2A52A, 0x6B2A06, 0x1C1008, 0x050302, 0xFFD978},
};
enum TierIndex { kBronze, kSilver, kGold, kPlatinum, kDiamond, kLegend };

constexpr float kPi = 3.14159265f;

// The shield, in units of r (y down): chamfered top corners, straight sides, a point at the bottom.
constexpr ImVec2 kShield[] = {{-0.60f, -1.00f}, {0.60f, -1.00f}, {0.86f, -0.74f}, {0.86f, 0.22f},
                              {0.00f, 1.00f},   {-0.86f, 0.22f}, {-0.86f, -0.74f}};
constexpr int kShieldPoints = 7;
constexpr float kInnerScale = 0.80f, kInnerDrop = -0.02f;

ImU32 Rgba(uint32_t rgb, float alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
}

uint32_t Mix(uint32_t a, uint32_t b, float f) {
  const auto ch = [&](int shift) {
    const float x = float((a >> shift) & 0xFF), y = float((b >> shift) & 0xFF);
    return uint32_t(std::lround(x + (y - x) * std::clamp(f, 0.0f, 1.0f))) << shift;
  };
  return ch(16) | ch(8) | ch(0);
}

struct Pen {
  ImDrawList* d;
  ImVec2 c;
  float r, alpha;
  ImVec2 At(ImVec2 p) const { return ImVec2(c.x + p.x * r, c.y + p.y * r); }
  ImVec2 At(float x, float y) const { return At(ImVec2(x, y)); }
};

// A convex polygon (unit points) filled with a top-to-bottom gradient: a fan from its centroid, each
// vertex coloured by its height, so the colour runs evenly whatever the shape.
void GradientPoly(const Pen& p, const ImVec2* pts, int n, uint32_t top, uint32_t bottom, float alpha) {
  float y0 = FLT_MAX, y1 = -FLT_MAX, cx = 0, cy = 0;
  for (int i = 0; i < n; ++i) {
    y0 = std::min(y0, pts[i].y);
    y1 = std::max(y1, pts[i].y);
    cx += pts[i].x / float(n);
    cy += pts[i].y / float(n);
  }
  const auto colour = [&](float y) { return Rgba(Mix(top, bottom, (y - y0) / std::max(y1 - y0, 1e-4f)), alpha); };
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  p.d->PrimReserve(n * 3, n + 1);
  const ImDrawIdx base = ImDrawIdx(p.d->_VtxCurrentIdx);
  p.d->PrimWriteVtx(p.At(cx, cy), uv, colour(cy));
  for (int i = 0; i < n; ++i) p.d->PrimWriteVtx(p.At(pts[i]), uv, colour(pts[i].y));
  for (int i = 0; i < n; ++i) {
    p.d->PrimWriteIdx(base);
    p.d->PrimWriteIdx(ImDrawIdx(base + 1 + i));
    p.d->PrimWriteIdx(ImDrawIdx(base + 1 + (i + 1) % n));
  }
}

void Outline(const Pen& p, const ImVec2* pts, int n, uint32_t rgb, float alpha, float width) {
  ImVec2 at[16];
  for (int i = 0; i < n && i < 16; ++i) at[i] = p.At(pts[i]);
  p.d->AddPolyline(at, std::min(n, 16), Rgba(rgb, alpha), ImDrawFlags_Closed, width * p.r);
}

// A disc fading from `rgb` at its centre to clear at radius `rad` (units of r): glows and glints.
void Glow(const Pen& p, ImVec2 at, float rad, uint32_t rgb, float alpha) {
  constexpr int kSides = 28;
  const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
  const ImVec2 centre = p.At(at);
  p.d->PrimReserve(kSides * 3, kSides + 1);
  const ImDrawIdx base = ImDrawIdx(p.d->_VtxCurrentIdx);
  p.d->PrimWriteVtx(centre, uv, Rgba(rgb, alpha));
  for (int i = 0; i < kSides; ++i) {
    const float a = 2 * kPi * float(i) / kSides;
    p.d->PrimWriteVtx(ImVec2(centre.x + std::cos(a) * rad * p.r, centre.y + std::sin(a) * rad * p.r), uv, Rgba(rgb, 0));
  }
  for (int i = 0; i < kSides; ++i) {
    p.d->PrimWriteIdx(base);
    p.d->PrimWriteIdx(ImDrawIdx(base + 1 + i));
    p.d->PrimWriteIdx(ImDrawIdx(base + 1 + (i + 1) % kSides));
  }
}

ImVec2 Mirror(ImVec2 v) { return ImVec2(-v.x, v.y); }

// Silver and up: two feathered wings each side, behind the shield.
void Wings(const Pen& p, const Tier& t) {
  const ImVec2 upper[] = {{-0.80f, -0.66f}, {-1.26f, -0.88f}, {-1.12f, -0.30f}, {-0.80f, -0.10f}};
  const ImVec2 lower[] = {{-0.80f, -0.18f}, {-1.10f, -0.22f}, {-0.98f, 0.14f}, {-0.72f, 0.26f}};
  for (int side = 0; side < 2; ++side) {
    for (const auto* wing : {upper, lower}) {
      ImVec2 pts[4];
      for (int i = 0; i < 4; ++i) pts[i] = side ? Mirror(wing[3 - i]) : wing[i];
      GradientPoly(p, pts, 4, t.mid, t.dark, p.alpha);
      Outline(p, pts, 4, Mix(t.dark, 0x000000, 0.4f), p.alpha * 0.9f, 0.035f);
    }
  }
}

// Platinum and up: two sticks crossed behind the shield, blades out at the bottom.
void Sticks(const Pen& p, const Tier& t) {
  for (int side = 0; side < 2; ++side) {
    const float k = side ? -1.0f : 1.0f;
    const ImVec2 top(-1.04f * k, -1.14f), heel(0.80f * k, 1.00f), toe(1.14f * k, 0.98f);
    p.d->AddLine(p.At(top), p.At(heel), Rgba(Mix(t.dark, 0x000000, 0.35f), p.alpha), 0.14f * p.r);
    p.d->AddLine(p.At(top), p.At(heel), Rgba(t.mid, p.alpha), 0.08f * p.r);
    p.d->AddLine(p.At(heel), p.At(toe), Rgba(Mix(t.dark, 0x000000, 0.35f), p.alpha), 0.16f * p.r);
    p.d->AddLine(p.At(heel), p.At(toe), Rgba(t.light, p.alpha), 0.09f * p.r);
    // Tape at the knob.
    p.d->AddLine(p.At(top), p.At(ImVec2(top.x + 0.16f * k, top.y + 0.19f)), Rgba(0xF4F4F4, p.alpha), 0.10f * p.r);
  }
}

// Gold and Platinum and Diamond: a peak on top. Legend: a three-point crown.
void Peak(const Pen& p, const Tier& t, bool crown) {
  if (!crown) {
    const ImVec2 peak[] = {{-0.24f, -0.99f}, {0.00f, -1.32f}, {0.24f, -0.99f}};
    GradientPoly(p, peak, 3, t.light, t.mid, p.alpha);
    Outline(p, peak, 3, Mix(t.dark, 0x000000, 0.4f), p.alpha * 0.9f, 0.035f);
    return;
  }
  const ImVec2 points[3][3] = {{{-0.56f, -0.99f}, {-0.42f, -1.26f}, {-0.20f, -0.99f}},
                               {{-0.22f, -0.99f}, {0.00f, -1.40f}, {0.22f, -0.99f}},
                               {{0.20f, -0.99f}, {0.42f, -1.26f}, {0.56f, -0.99f}}};
  for (const auto& tri : points) {
    GradientPoly(p, tri, 3, t.light, t.mid, p.alpha);
    Outline(p, tri, 3, Mix(t.dark, 0x000000, 0.4f), p.alpha * 0.9f, 0.035f);
    p.d->AddCircleFilled(p.At(tri[1]), 0.06f * p.r, Rgba(t.light, p.alpha), 12);
  }
}

// A point `u` (0..1) of the way round the shield's outline.
ImVec2 AlongShield(float u) {
  float total = 0, len[kShieldPoints];
  for (int i = 0; i < kShieldPoints; ++i) {
    const ImVec2 a = kShield[i], b = kShield[(i + 1) % kShieldPoints];
    len[i] = std::hypot(b.x - a.x, b.y - a.y);
    total += len[i];
  }
  float at = std::fmod(std::max(u, 0.0f), 1.0f) * total;
  for (int i = 0; i < kShieldPoints; ++i) {
    if (at <= len[i]) {
      const ImVec2 a = kShield[i], b = kShield[(i + 1) % kShieldPoints];
      const float f = at / len[i];
      return ImVec2(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f);
    }
    at -= len[i];
  }
  return kShield[0];
}

int TierIndexOf(int level) {
  for (int i = 0; i < int(std::size(kTiers)); ++i)
    if (level <= kTiers[i].last) return i;
  return kLegend;
}

}  // namespace

const Tier& TierOf(int level) { return kTiers[TierIndexOf(std::clamp(level, 1, kMaxLevel))]; }

Extent ExtentOf(int level) {
  const int tier = TierIndexOf(std::clamp(level, 1, kMaxLevel));
  return {tier >= kPlatinum ? 1.30f : tier >= kSilver ? 1.26f : 0.88f,
          tier == kLegend ? 1.46f : tier >= kGold ? 1.34f : 1.02f};
}

void Draw(ImDrawList* draw, ImFont* font, ImVec2 centre, float r, int level, float alpha, double time) {
  const bool known = level >= 1;
  level = std::clamp(level, 1, kMaxLevel);
  const int tier_index = TierIndexOf(level);
  const Tier& t = kTiers[tier_index];
  const Pen p{draw, centre, r, alpha};
  const float tt = float(time);

  // Behind: the Legend's glow, the sticks, the wings.
  if (tier_index == kLegend) Glow(p, ImVec2(0, -0.05f), 1.75f, 0xF26A21, alpha * (0.38f + 0.10f * std::sin(tt * 2.4f)));
  if (tier_index >= kPlatinum) Sticks(p, t);
  if (tier_index >= kSilver) Wings(p, t);
  // A soft shadow under the shield so it reads on white ice.
  Glow(p, ImVec2(0.04f, 0.10f), 1.25f, 0x000000, alpha * 0.35f);

  // The shield: a metal rim, the dark field inside it.
  GradientPoly(p, kShield, kShieldPoints, t.light, t.dark, alpha);
  ImVec2 inner[kShieldPoints];
  for (int i = 0; i < kShieldPoints; ++i)
    inner[i] = ImVec2(kShield[i].x * kInnerScale, kShield[i].y * kInnerScale + kInnerDrop);
  if (tier_index == kDiamond || tier_index == kLegend) {
    // Facets cut into the rim: every other edge's band a little lighter.
    for (int i = 0; i < kShieldPoints; i += 2) {
      const int j = (i + 1) % kShieldPoints;
      const ImVec2 facet[] = {kShield[i], kShield[j], inner[j], inner[i]};
      GradientPoly(p, facet, 4, 0xFFFFFF, t.light, alpha * 0.28f);
    }
  }
  GradientPoly(p, inner, kShieldPoints, t.field_top, t.field_bottom, alpha);
  Outline(p, inner, kShieldPoints, t.light, alpha * 0.75f, 0.03f);
  Outline(p, kShield, kShieldPoints, Mix(t.dark, 0x000000, 0.45f), alpha, 0.05f);
  if (tier_index >= kGold) Peak(p, t, tier_index == kLegend);

  // A faceoff circle in the field, its hash marks either side.
  const ImVec2 dot(0, -0.10f);
  draw->AddCircle(p.At(dot), 0.50f * r, Rgba(t.mid, alpha * 0.55f), 40, 0.045f * r);
  for (const float k : {-1.0f, 1.0f})
    for (const float dy : {-0.11f, 0.11f})
      draw->AddLine(p.At(dot.x + 0.50f * k, dot.y + dy), p.At(dot.x + 0.64f * k, dot.y + dy),
                    Rgba(t.mid, alpha * 0.55f), 0.045f * r);

  // "LVL" over the number, the number, four pips for the way through the tier.
  // Centred on the glyphs' ink, not the line box (which has room above and below for other letters,
  // so digits sat off centre): the drawn shapes' box, from the baked glyphs' corners.
  const auto text_at = [&](const std::string& s, float size, ImVec2 mid, uint32_t rgb, float shadow) {
    ImFontBaked* baked = font->GetFontBaked(size);
    const float k = baked && baked->Size > 0 ? size / baked->Size : 1.0f;
    float pen = 0, x0 = FLT_MAX, x1 = -FLT_MAX, y0 = FLT_MAX, y1 = -FLT_MAX;
    for (const char ch : s) {
      const ImFontGlyph* g = baked ? baked->FindGlyph(ImWchar(static_cast<unsigned char>(ch))) : nullptr;
      if (!g) continue;
      if (g->Visible) {
        x0 = std::min(x0, pen + g->X0 * k);
        x1 = std::max(x1, pen + g->X1 * k);
        y0 = std::min(y0, g->Y0 * k);
        y1 = std::max(y1, g->Y1 * k);
      }
      pen += g->AdvanceX * k;
    }
    ImVec2 at;
    if (x1 > x0 && y1 > y0) {
      at = ImVec2(mid.x - (x0 + x1) / 2, mid.y - (y0 + y1) / 2);
    } else {
      const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, s.c_str());
      at = ImVec2(mid.x - ts.x / 2, mid.y - ts.y / 2);
    }
    if (shadow > 0)
      draw->AddText(font, size, ImVec2(at.x + 0.035f * r, at.y + 0.045f * r), Rgba(0x000000, alpha * shadow), s.c_str());
    draw->AddText(font, size, at, Rgba(rgb, alpha), s.c_str());
  };
  text_at("LVL", 0.22f * r, p.At(0, -0.60f), t.light, 0.6f);
  const std::string number = known ? std::to_string(level) : "-";
  float size = 0.86f * r;
  while (size > 0.3f * r && font->CalcTextSizeA(size, FLT_MAX, 0, number.c_str()).x > 1.02f * r) size *= 0.94f;
  text_at(number, size, p.At(0, -0.10f), t.number, 0.8f);
  const int span = t.last - t.first + 1;
  const int lit = tier_index == kLegend ? 4 : std::clamp((level - t.first) * 4 / std::max(span, 1) + 1, 1, 4);
  for (int i = 0; i < 4; ++i) {
    const ImVec2 at = p.At(-0.27f + 0.18f * float(i), 0.46f);
    const float h = 0.065f * r;
    const ImVec2 pts[] = {{at.x, at.y - h}, {at.x + h, at.y}, {at.x, at.y + h}, {at.x - h, at.y}};
    const bool on = known && i < lit;
    draw->AddConvexPolyFilled(pts, 4, on ? Rgba(t.light, alpha) : Rgba(0xFFFFFF, alpha * 0.18f));
  }

  // Diamond and Legend: a glint running round the rim.
  if (tier_index >= kDiamond) Glow(p, AlongShield(tt * 0.22f), 0.22f, 0xFFFFFF, alpha * 0.85f);
}

bool SheetEnabled() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_LEVEL_BADGE_SHEET");
    return v && *v == '1';
  }();
  return on;
}

void DrawSheet(ImDrawList* draw, ImFont* font, ImVec2 display, double t) {
  static constexpr int kLevels[] = {1, 6, 11, 16, 20, 25, 30, 35, 40, 45, 50, 55,
                                    60, 65, 70, 75, 80, 85, 90, 99, 100};
  constexpr int kColumns = 7;
  const int rows = (int(std::size(kLevels)) + kColumns - 1) / kColumns;
  const float cell = std::min(display.x / (kColumns + 0.5f), display.y / (rows + 0.6f));
  const float x0 = (display.x - cell * kColumns) / 2, y0 = (display.y - cell * rows) / 2;
  draw->AddRectFilled(ImVec2(0, 0), display, IM_COL32(18, 22, 30, 255));
  for (int i = 0; i < int(std::size(kLevels)); ++i) {
    const ImVec2 c(x0 + cell * (float(i % kColumns) + 0.5f), y0 + cell * (float(i / kColumns) + 0.47f));
    Draw(draw, font, c, cell * 0.27f, kLevels[i], 1.0f, t);
    const Tier& tier = TierOf(kLevels[i]);
    const float size = cell * 0.085f;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, tier.name);
    draw->AddText(font, size, ImVec2(c.x - ts.x / 2, c.y + cell * 0.39f), Rgba(tier.light, 0.9f), tier.name);
  }
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_INFO("[level-badge] sheet: {} badges, {}x{}", std::size(kLevels), display.x, display.y);
  }
}

}  // namespace nhl::ui::level_badge
