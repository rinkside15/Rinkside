// Draws the card backgrounds (online/client/ui/nhl_scorer_backgrounds.cpp, the game's own source) to raw pictures without
// the game: ImGui builds the shapes, a small software rasterizer fills them. card_previews.py builds and
// runs this; see it for the outputs.
//
//   previews list
//       one JSON line per background: id, name, challenge, stat, need, vertices (the most over 6 s, as a
//       lobby card) moved (how much the picture changes in 1.1 s, 0..255 averaged) and art (its painted
//       picture was found and has a card's shape)
//   previews draw <id> <bare|scorer|lobby> <width> <height> <first second> <step> <frames>
//       raw RGB frames on stdout. bare: the art alone; scorer / lobby: laid out as on that card.
//   previews badges <width> <height> <second>
//       one raw RGB frame: the level badges' sheet (level_badge::DrawSheet)
//   previews goal <id> <scale> <second> <goals this game> <level> <gamertag> <tag colour hex[,glow hex], or -> <career line known: 0|1>
//       one raw RGB frame, 530 x 150 times the scale: the whole scorer card (nhl_scorer_card.cpp) over ice

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <imgui.h>

#include "online/client/lobby/lobby_pictures.h"
#include "online/client/profile/account.h"
#include "online/client/profile/name_tags.h"
#include "online/client/ui/nhl_card_art.h"
#include "online/client/ui/nhl_card_sheet.h"
#include "online/client/ui/nhl_level_badge.h"
#include "online/client/ui/nhl_lobby_pictures.h"
#include "online/client/ui/nhl_scorer_backgrounds.h"
#include "online/client/ui/nhl_scorer_card.h"
#include "shared/renderer/core/rinkside_style.h"

// What the backgrounds' file asks of the rest of the game: nobody is signed in.
namespace nhl::account {
std::string Username() { return ""; }
std::optional<CardBackgrounds> FetchCardBackgrounds() { return std::nullopt; }
std::string EquipCardBackground(const std::string&) { return "no server"; }
std::string UnlockCardSecret(const std::string&, std::string*) { return "no server"; }
}  // namespace nhl::account
namespace nhl::name_tags {
std::string CardBackground(std::string_view) { return ""; }
void Forget(std::string_view) {}
std::optional<Style> g_style;
std::optional<Style> ForGamertag(std::string_view) { return g_style; }
}  // namespace nhl::name_tags
namespace nhl::lobby_pictures {
std::shared_ptr<const Picture> PictureForName(const std::string&) { return nullptr; }
}  // namespace nhl::lobby_pictures

namespace nhl::ui {
// The game's own (nhl_lobby_pictures.cpp) needs its textures; this is its look for a player without a picture.
void DrawPerson(ImDrawList* draw, rex::ui::ImGuiDrawer*, const std::string& name, ImVec2 center, float diameter, float alpha, ImU32 disc,
                ImU32 ink, ImFont* font) {
  const auto faded = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | ImU32(255 * alpha) << IM_COL32_A_SHIFT; };
  draw->AddCircleFilled(center, diameter / 2, faded(disc), 48);
  const char letter[2] = {char(std::toupper(static_cast<unsigned char>(name.empty() ? '?' : name[0]))), 0};
  const float size = diameter * 0.46f;
  const ImVec2 e = font->CalcTextSizeA(size, FLT_MAX, 0, letter);
  draw->AddText(font, size, ImVec2(center.x - e.x / 2, center.y - e.y / 2), faded(ink), letter);
}
}  // namespace nhl::ui

namespace bg = nhl::ui::scorer_backgrounds;

namespace {
struct Texture {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
};
Texture g_piracy;  // CARD_PIRACY=<w>x<h>:<raw RGBA file>
constexpr ImTextureID kPiracyId = 2;
// The painted cards' layers: CARD_ART=<folder> of <id>.rgba files (a line "<w> <h>", then raw RGBA), the decoded
// shared/assets/card-art pictures. Textures are numbered from kFirstArt.
constexpr ImTextureID kFirstArt = 100;
std::vector<Texture> g_art;
int g_missing = 0;
double g_sheet_time = 0;

bg::Layers LoadLayers(const char* id, int halvings) {
  const char* folder = std::getenv("CARD_ART");
  FILE* f = folder ? std::fopen((std::string(folder) + "/" + id + ".rgba").c_str(), "rb") : nullptr;
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  if (f && std::fscanf(f, "%d %d", &w, &h) == 2 && std::fgetc(f) == '\n' && w > 0 && h > 0 && w <= 8192 && h <= 8192) {
    px.resize(size_t(w) * h * 4);
    if (std::fread(px.data(), 1, px.size(), f) != px.size()) px.clear();
  }
  if (f) std::fclose(f);
  return bg::SplitSheet(px.empty() ? nullptr : px.data(), w, h, halvings);
}

void LoadPiracy() {
  const char* v = std::getenv("CARD_PIRACY");
  char file[1024];
  if (!v || std::sscanf(v, "%dx%d:%1023[^\n]", &g_piracy.w, &g_piracy.h, file) != 3) return;
  g_piracy.rgba.resize(size_t(g_piracy.w) * g_piracy.h * 4);
  FILE* f = std::fopen(file, "rb");
  if (!f || std::fread(g_piracy.rgba.data(), 1, g_piracy.rgba.size(), f) != g_piracy.rgba.size()) g_piracy = {};
  if (f) std::fclose(f);
}

constexpr int kSuper = 3;  // samples a pixel, each way

struct Raster {
  int w, h;  // in samples
  std::vector<float> rgb;
  Raster(int pw, int ph) : w(pw * kSuper), h(ph * kSuper), rgb(size_t(w) * h * 3, 0.0f) {}

  static void Sample(const uint8_t* px, int tw, int th, float u, float v, float out[4]) {
    const float x = std::clamp(u * tw - 0.5f, 0.0f, float(tw - 1)), y = std::clamp(v * th - 0.5f, 0.0f, float(th - 1));
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, tw - 1), y1 = std::min(y0 + 1, th - 1);
    const float fx = x - x0, fy = y - y0;
    for (int k = 0; k < 4; ++k) {
      const auto at = [&](int ax, int ay) { return float(px[(size_t(ay) * tw + ax) * 4 + k]); };
      out[k] = ((at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy) / 255.0f;
    }
  }

  void Triangle(const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c, const ImVec4& clip, const uint8_t* tex, int tw,
                int th) {
    const float k = float(kSuper);
    const float ax = a.pos.x * k, ay = a.pos.y * k, bx = b.pos.x * k, by = b.pos.y * k, cx = c.pos.x * k, cy = c.pos.y * k;
    const float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (std::fabs(area) < 1e-6f) return;
    const int x0 = std::max(int(std::floor(std::max(std::min({ax, bx, cx}), clip.x * k))), 0);
    const int x1 = std::min(int(std::ceil(std::min(std::max({ax, bx, cx}), clip.z * k))), w);
    const int y0 = std::max(int(std::floor(std::max(std::min({ay, by, cy}), clip.y * k))), 0);
    const int y1 = std::min(int(std::ceil(std::min(std::max({ay, by, cy}), clip.w * k))), h);
    // The top-left rule, so triangles that share an edge don't fill it twice.
    const float sign = area > 0 ? 1.0f : -1.0f;
    const auto owns = [&](float ex, float ey) { ex *= sign, ey *= sign; return ey < 0 || (ey == 0 && ex > 0); };
    const bool oa = owns(cx - bx, cy - by), ob = owns(ax - cx, ay - cy), oc = owns(bx - ax, by - ay);
    const auto unpack = [](ImU32 col, float out[4]) { for (int i = 0; i < 4; ++i) out[i] = float((col >> (8 * i)) & 0xFF) / 255.0f; };
    float ca[4], cb[4], cc[4];
    unpack(a.col, ca), unpack(b.col, cb), unpack(c.col, cc);
    const bool flat = a.uv.x == b.uv.x && a.uv.y == b.uv.y && a.uv.x == c.uv.x && a.uv.y == c.uv.y;
    float one[4];
    if (flat) Sample(tex, tw, th, a.uv.x, a.uv.y, one);
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x) {
        // In doubles, each edge on its own, so two triangles agree about the pixels along the edge they share.
        const double px = x + 0.5, py = y + 0.5;
        const double ea = ((bx - px) * (cy - py) - (by - py) * (cx - px)) * sign, eb = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) * sign;
        const double ec = ((ax - px) * (by - py) - (ay - py) * (bx - px)) * sign;
        const float wa = float(ea / std::fabs(area)), wb = float(eb / std::fabs(area)), wc = float(ec / std::fabs(area));
        if (wa < 0 || wb < 0 || wc < 0 || (wa == 0 && !oa) || (wb == 0 && !ob) || (wc == 0 && !oc)) continue;
        float tx[4];
        if (flat) std::memcpy(tx, one, sizeof(tx));
        else Sample(tex, tw, th, a.uv.x * wa + b.uv.x * wb + c.uv.x * wc, a.uv.y * wa + b.uv.y * wb + c.uv.y * wc, tx);
        const float al = (ca[3] * wa + cb[3] * wb + cc[3] * wc) * tx[3];
        float* p = &rgb[(size_t(y) * w + x) * 3];
        for (int i = 0; i < 3; ++i) p[i] += ((ca[i] * wa + cb[i] * wb + cc[i] * wc) * tx[i] - p[i]) * al;
      }
  }

  std::vector<uint8_t> Resolve() const {
    const int pw = w / kSuper, ph = h / kSuper;
    std::vector<uint8_t> out(size_t(pw) * ph * 3);
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x)
        for (int i = 0; i < 3; ++i) {
          float sum = 0;
          for (int sy = 0; sy < kSuper; ++sy)
            for (int sx = 0; sx < kSuper; ++sx) sum += rgb[(size_t(y * kSuper + sy) * w + x * kSuper + sx) * 3 + i];
          out[(size_t(y) * pw + x) * 3 + i] = uint8_t(std::clamp(sum / (kSuper * kSuper) * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    return out;
  }
};

// One frame of what `paint` draws; its vertex count in *vertices.
template <typename Paint>
std::vector<uint8_t> Shot(int w, int h, int* vertices, bool pixels, const Paint& paint) {
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(float(w), float(h));
  io.DeltaTime = 1 / 60.0f;
  ImGui::NewFrame();
  ImDrawList* d = ImGui::GetBackgroundDrawList();
  const int before = d->VtxBuffer.Size;
  paint(d);
  if (vertices) *vertices = d->VtxBuffer.Size - before;
  ImGui::Render();
  ImDrawData* data = ImGui::GetDrawData();
  if (data->Textures)
    for (ImTextureData* tex : *data->Textures) {
      if (tex->Status == ImTextureStatus_WantCreate) tex->SetTexID(ImTextureID(reinterpret_cast<intptr_t>(tex)));
      if (tex->Status == ImTextureStatus_WantDestroy) tex->SetTexID(ImTextureID_Invalid), tex->SetStatus(ImTextureStatus_Destroyed);
      else tex->SetStatus(ImTextureStatus_OK);
    }
  if (!pixels) return {};
  Raster r(w, h);
  for (const ImDrawList* list : data->CmdLists)
    for (const ImDrawCmd& cmd : list->CmdBuffer) {
      const ImTextureID id = cmd.GetTexID();
      const uint8_t* px = nullptr;
      int tw = 0, th = 0;
      if (id == kPiracyId) {
        px = g_piracy.rgba.data(), tw = g_piracy.w, th = g_piracy.h;
      } else if (id >= kFirstArt && id < kFirstArt + g_art.size()) {
        const Texture& t = g_art[size_t(id - kFirstArt)];
        px = t.rgba.data(), tw = t.w, th = t.h;
      } else {
        const auto* tex = reinterpret_cast<const ImTextureData*>(intptr_t(id));
        px = tex->Pixels, tw = tex->Width, th = tex->Height;
      }
      const ImDrawIdx* idx = list->IdxBuffer.Data + cmd.IdxOffset;
      const ImDrawVert* v = list->VtxBuffer.Data + cmd.VtxOffset;
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) r.Triangle(v[idx[i]], v[idx[i + 1]], v[idx[i + 2]], cmd.ClipRect, px, tw, th);
    }
  return r.Resolve();
}

std::vector<uint8_t> Frame(const bg::Background& b, const std::string& mode, int w, int h, double t, int* vertices, bool pixels = true) {
  return Shot(w, h, vertices, pixels, [&](ImDrawList* d) {
    bg::Canvas c{d, ImVec2(0, 0), ImVec2(float(w), float(h)), h / 74.0f, 1.0f, t, 0xF26A21u, ImGui::GetFont(), bg::kNoPicture};
    if (mode == "bare") {
      c.bare = true;
    } else if (mode == "lobby") {
      c.focus_max = ImVec2(float(h), float(h));
    }
    b.draw(c);
  });
}

// The whole scorer card over ice.
std::vector<uint8_t> GoalFrame(const char* id, float s, float t, const nhl::scorer_banner::Banner& b, bool pixels) {
  const int w = int(530 * s), h = int(150 * s);
  return Shot(w, h, nullptr, pixels, [&](ImDrawList* d) {
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(float(w), float(h)), 0xFFE6DCD2, 0xFFE6DCD2, 0xFFFAF4EE, 0xFFFAF4EE);
    nhl::ui::DrawScorerCard(d, nullptr, b, id, ImVec2(30 * s, 28 * s), s, 1.0f, t, 265 * s);
  });
}

std::string Quoted(const char* s) {
  std::string out = "\"";
  for (; *s; ++s) {
    if (*s == '"' || *s == '\\') out += '\\';
    out += *s;
  }
  return out + "\"";
}
const char* StatName(bg::Stat s) {
  switch (s) {
    case bg::Stat::kNone: return "";
    case bg::Stat::kGoals: return "goals";
    case bg::Stat::kAssists: return "assists";
    case bg::Stat::kPoints: return "points";
    case bg::Stat::kGames: return "games";
    case bg::Stat::kWins: return "wins";
    case bg::Stat::kGranted: return "granted";
    case bg::Stat::kLevel: return "level";
    case bg::Stat::kSecret: return "secret";
    case bg::Stat::kRandom: return "random";
  }
  return "?";
}
}  // namespace

namespace nhl::ui::scorer_backgrounds {
void SetDrawer(rex::ui::ImGuiDrawer*) {}
ImTextureID PictureOf(Picture, ImVec2* size) {
  if (g_piracy.rgba.empty()) return ImTextureID{};
  if (size) *size = ImVec2(float(g_piracy.w), float(g_piracy.h));
  return kPiracyId;
}
Art ArtOf(const char* id, float height) {
  static std::map<std::pair<std::string, int>, Art> made;
  const std::pair<std::string, int> key(id, HalvingsFor(height, 256));
  if (const auto it = made.find(key); it != made.end()) return it->second;
  Layers l = LoadLayers(id, key.second);
  if (!l.w) ++g_missing;
  const auto texture = [&](std::vector<uint8_t>& px) {
    if (px.empty()) return ImTextureID{};
    g_art.push_back({l.w, l.h, std::move(px)});
    return ImTextureID(kFirstArt + g_art.size() - 1);
  };
  Art a;
  a.back = texture(l.back), a.hero = texture(l.hero), a.lit = texture(l.lit), a.dark = l.dark, a.light = l.light;
  return made[key] = a;
}
}  // namespace nhl::ui::scorer_backgrounds

namespace nhl::ui::level_badge {
ImTextureID ArtOf(const char* tier, float diameter) {
  static std::map<std::pair<std::string, int>, ImTextureID> made;
  const int halvings = bg::HalvingsFor(diameter, 512);
  const auto [it, fresh] = made.try_emplace({tier, halvings}, ImTextureID{});
  if (!fresh) return it->second;
  const char* folder = std::getenv("CARD_BADGES");
  FILE* f = folder ? std::fopen((std::string(folder) + "/" + tier + ".rgba").c_str(), "rb") : nullptr;
  std::vector<uint8_t> px(512 * 640 * 4);
  const bool read = f && std::fread(px.data(), 1, px.size(), f) == px.size();
  if (f) std::fclose(f);
  if (!read) return ImTextureID{};
  g_art.push_back({512 >> halvings, 640 >> halvings, bg::Shrunk(px, 512, 640, halvings)});
  return it->second = ImTextureID(kFirstArt + g_art.size() - 1);
}
}  // namespace nhl::ui::level_badge

int main(int argc, char** argv) {
  LoadPiracy();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  if (const char* font = std::getenv("CARD_FONT")) io.Fonts->AddFontFromFileTTF(font, 40);
  if (const char* font = std::getenv("CARD_DISPLAY_FONT")) rinkside::GetFonts().display = io.Fonts->AddFontFromFileTTF(font, 44);
  rinkside::GetFonts().bold = io.Fonts->Fonts.empty() ? nullptr : io.Fonts->Fonts[0];
  size_t count = 0;
  const bg::Background* all = bg::All(&count);
  if (argc >= 2 && !std::strcmp(argv[1], "list")) {
    for (size_t i = 0; i < count; ++i) {
      const auto& b = all[i];
      int most = 0;
      for (int k = 0; k < 24; ++k) {
        int v = 0;
        Frame(b, "lobby", 439, 73, k * 0.25, &v, false);
        most = std::max(most, v);
      }
      const auto a = Frame(b, "bare", 220, 55, 1.0, nullptr), e = Frame(b, "bare", 220, 55, 2.1, nullptr);
      double moved = 0;
      for (size_t p = 0; p < a.size(); ++p) moved += std::abs(int(a[p]) - int(e[p]));
      std::printf("{\"id\": %s, \"name\": %s, \"challenge\": %s, \"stat\": %s, \"need\": %d, \"vertices\": %d, \"moved\": %.3f, \"art\": %s}\n",
                  Quoted(b.id).c_str(), Quoted(b.name).c_str(), Quoted(b.challenge).c_str(), Quoted(StatName(b.stat)).c_str(), b.need,
                  most, moved / double(a.size()), g_missing ? "false" : "true");
      g_missing = 0;
    }
    return 0;
  }
  if (argc == 10 && !std::strcmp(argv[1], "goal")) {
    nhl::scorer_banner::Banner b;
    b.gamertag = argv[7], b.goals_this_game = std::atoi(argv[5]), b.level = std::atoi(argv[6]);
    if (std::strcmp(argv[8], "-")) {
      const char* glow = std::strchr(argv[8], ',');
      nhl::name_tags::g_style = nhl::name_tags::Style{uint32_t(std::strtoul(argv[8], nullptr, 16)), {}};
      if (glow) nhl::name_tags::g_style->glow = uint32_t(std::strtoul(glow + 1, nullptr, 16));
    }
    if (std::atoi(argv[9])) b.goals = 148, b.assists = 161, b.points = 309, b.games = 220;
    const float s = float(std::atof(argv[3])), t = float(std::atof(argv[4]));
    GoalFrame(argv[2], s, t, b, false);  // the font's glyphs are made on first use
    const auto px = GoalFrame(argv[2], s, t, b, true);
    std::fwrite(px.data(), 1, px.size(), stdout);
    return 0;
  }
  if (argc == 5 && !std::strcmp(argv[1], "badges")) {
    const int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    const auto sheet = [](ImDrawList* d) { nhl::ui::level_badge::DrawSheet(d, ImGui::GetFont(), ImGui::GetIO().DisplaySize, g_sheet_time); };
    g_sheet_time = std::atof(argv[4]);
    Shot(w, h, nullptr, false, sheet);
    const auto px = Shot(w, h, nullptr, true, sheet);
    std::fwrite(px.data(), 1, px.size(), stdout);
    return 0;
  }
  if (argc != 9 || std::strcmp(argv[1], "draw")) return std::fprintf(stderr, "usage: see the top of previews.cpp\n"), 2;
  const bg::Background& b = bg::Find(argv[2]);
  if (std::strcmp(b.id, argv[2])) return std::fprintf(stderr, "no background %s\n", argv[2]), 2;
  const int w = std::atoi(argv[4]), h = std::atoi(argv[5]), frames = std::atoi(argv[8]);
  Frame(b, argv[3], w, h, 0, nullptr, false);  // the font's glyphs are made on first use
  for (int i = 0; i < frames; ++i) {
    const auto px = Frame(b, argv[3], w, h, std::atof(argv[6]) + i * std::atof(argv[7]), nullptr);
    std::fwrite(px.data(), 1, px.size(), stdout);
  }
  return 0;
}
