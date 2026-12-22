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

// The emblem's picture (tools/content/card_art/badge_pack.py): 3 x 3 units of `r`, 512 x 512, then the row of gems (its rows
// kGemRow .. +128) lit, drawn over the emblem a gem at a time.
constexpr float kHalf = 1.5f, kSheetTall = 640.0f / 512, kGemRow = 268.0f / 512, kGemTall = 128.0f / 512;
constexpr ImVec2 kGems[] = {{-0.255f, 0.46f}, {-0.085f, 0.46f}, {0.085f, 0.46f}, {0.255f, 0.46f}};
constexpr float kGemHalf = 0.085f;  // half the way to the next gem

// A four-point star: the light catching an edge.
void Star(const Pen& p, ImVec2 at, float rad, float alpha) {
  if (alpha <= 0) return;
  const ImVec2 c = p.At(at);
  const float r = rad * p.r, w = r * 0.14f;
  const ImU32 col = Rgba(0xFFFFFF, alpha);
  p.d->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + w, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - w, c.y), col);
  p.d->AddQuadFilled(ImVec2(c.x - r, c.y), ImVec2(c.x, c.y - w), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + w), col);
  Glow(p, at, rad * 0.6f, 0xFFFFFF, alpha * 0.5f);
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

  // Behind: the Legend's glow, and a soft shadow so it reads on white ice.
  if (tier_index == kLegend) Glow(p, ImVec2(0, -0.05f), 1.75f, 0xF26A21, alpha * (0.38f + 0.10f * std::sin(tt * 2.4f)));
  Glow(p, ImVec2(0.04f, 0.10f), 1.25f, 0x000000, alpha * 0.35f);

  const ImTextureID art = ArtOf(t.name, 2 * kHalf * r);
  if (art) {
    draw->AddImage(art, p.At(-kHalf, -kHalf), p.At(kHalf, kHalf), ImVec2(0, 0), ImVec2(1, 1 / kSheetTall), Rgba(0xFFFFFF, alpha));
  } else {  // its picture is missing, or comes in a frame or two: the bare shield
    GradientPoly(p, kShield, kShieldPoints, t.light, t.dark, alpha);
    ImVec2 inner[kShieldPoints];
    for (int i = 0; i < kShieldPoints; ++i) inner[i] = ImVec2(kShield[i].x * 0.8f, kShield[i].y * 0.8f - 0.02f);
    GradientPoly(p, inner, kShieldPoints, t.field_top, t.field_bottom, alpha);
  }

  // The number, then the gems lit for the way through the tier.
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
    for (int i = 0; i < 8 && shadow > 0; ++i) {  // a dark edge, a little lower
      const float a = kPi * float(i) / 4;
      draw->AddText(font, size, ImVec2(at.x + std::cos(a) * 0.03f * r, at.y + (std::sin(a) * 0.03f + 0.02f) * r), Rgba(0x000000, alpha * shadow), s.c_str());
    }
    const int first = draw->VtxBuffer.Size;
    draw->AddText(font, size, at, Rgba(rgb, alpha), s.c_str());
    for (int i = first; i < draw->VtxBuffer.Size; ++i) {  // white at the top, the tier's metal at the foot
      ImDrawVert& v = draw->VtxBuffer[i];
      v.col = Rgba(Mix(rgb, t.light, std::clamp((v.pos.y - mid.y) / (size * 0.36f) * 0.5f + 0.5f, 0.0f, 1.0f)), alpha);
    }
  };
  const std::string number = known ? std::to_string(level) : "-";
  float size = 0.86f * r;
  while (size > 0.3f * r && font->CalcTextSizeA(size, FLT_MAX, 0, number.c_str()).x > 1.02f * r) size *= 0.94f;
  text_at(number, size, p.At(0, -0.10f), t.number, 0.35f);
  const int span = t.last - t.first + 1;
  const int lit = tier_index == kLegend ? 4 : std::clamp((level - t.first) * 4 / std::max(span, 1) + 1, 1, 4);
  for (int i = 0; known && i < lit; ++i) {
    const ImVec2 g = kGems[i];
    // Its own half of the way to each neighbour; the end ones take their light on out.
    const float x0 = i ? g.x - kGemHalf : g.x - 2 * kGemHalf, x1 = i < 3 ? g.x + kGemHalf : g.x + 2 * kGemHalf;
    if (!art) {
      Glow(p, g, 0.08f, t.light, alpha);
      continue;
    }
    const float y0 = kGemRow * 2 * kHalf - kHalf, y1 = y0 + kGemTall * 2 * kHalf;
    const float beat = i + 1 == lit ? 0.80f + 0.20f * std::sin(tt * 3.0f) : 1.0f;  // the one reached last breathes
    draw->AddImage(art, p.At(x0, y0), p.At(x1, y1), ImVec2((x0 + kHalf) / (2 * kHalf), 1 / kSheetTall), ImVec2((x1 + kHalf) / (2 * kHalf), 1),
                   Rgba(0xFFFFFF, alpha * beat));
  }

  // Light catching the metal: on the rim's corners in turn, from Gold on the peak too; round the whole rim for Diamond and Legend.
  const ImVec2 catches[] = {{-0.80f, -0.71f}, {0.02f, -1.28f}, {0.80f, 0.20f}, {0.57f, -0.94f}, {-0.80f, 0.20f}};
  const float turn = tt / 1.7f, in = turn - std::floor(turn);
  const int which = int(std::fmod(std::floor(turn), float(std::size(catches))));
  if (tier_index >= kSilver && (which != 1 || tier_index >= kGold))
    Star(p, catches[which], 0.24f * std::sin(std::min(in * 2, 1.0f) * kPi), alpha * 0.9f * std::sin(std::min(in * 2, 1.0f) * kPi));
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
