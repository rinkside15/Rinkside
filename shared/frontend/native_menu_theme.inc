// Native ION menu artwork. Included by branding_assets.cpp after the BIG and XPR2 codecs.
// Keep the original Apt movies, hit areas, text, team art and input glyphs.
namespace native_menu {
enum class Surface { Focus, Arrow, Accent, Panel, Arena };
struct Part {
  const char *texture;
  Surface surface;
};

Entry &Find(std::vector<Entry> &entries, std::string_view id) {
  for (auto &e : entries)
    if (!e.marker && e.name == id) return e;
  throw std::runtime_error("missing menu entry " + std::string(id));
}

#include "native_menu_detail.inc"

bool Enabled() {
  const char *value = std::getenv("NHL_NATIVE_MENU_THEME");
  return !value || std::string_view(value) != "0";
}

// Redraw a single textured Apt quad from high-resolution artwork. Coordinates in
// the fill are in texels, including the origin, so the layout stays unchanged.
constexpr unsigned kArtScale = 4;
Bytes RedrawQuad(std::vector<Entry> &entries, const char *textureId, const char *shapeId,
                 unsigned originalWidth, float originX, float originY, const Image &art,
                 unsigned visibleWidth, unsigned visibleHeight) {
  auto &texture = Find(entries, textureId);
  auto &shape = Find(entries, shapeId);
  auto data = Unpack(texture.bytes);
  auto geometry = Unpack(shape.bytes);
  auto layout = Describe(data);
  const float fill[] = {1, 0, 0, 1, originX, originY};
  if (layout.w != originalWidth || layout.h != 32 || layout.max_level ||
      layout.format != kDxt5 || geometry.size() != 288 || Word(geometry, 4) != 1 ||
      Word(geometry, 0x34) != unsigned(std::stoul(textureId)) - 1 ||
      art.w > visibleWidth * kArtScale || art.h > visibleHeight * kArtScale)
    throw std::runtime_error("unexpected native menu quad");
  for (unsigned i = 0; i < 6; ++i) {
    if (Word(geometry, 0x40 + 4 * i) != std::bit_cast<uint32_t>(fill[i]))
      throw std::runtime_error("unexpected native menu fill");
    Store(geometry, 0x40 + 4 * i, std::bit_cast<uint32_t>(fill[i] * kArtScale));
  }
  layout.w *= kArtScale;
  layout.h *= kArtScale;
  Store(data, 0x50, (Word(data, 0x50) & ~0x3ffffffu) |
                    ((layout.h - 1) << 13) | (layout.w - 1));
  Image img{layout.w, layout.h, Bytes(size_t(layout.w) * layout.h * 4)};
  Over(img, art, (visibleWidth * kArtScale - art.w) / 2, (visibleHeight * kArtScale - art.h) / 2);
  StoreLossless(data, layout, std::move(img));
  shape.bytes = std::move(geometry);
  return data;
}

void PrepareTicker(const std::filesystem::path &root, const std::filesystem::path &cache) {
  constexpr auto path = "fe/ion/external/ion_sports07/components/stdticker.big";
  if (nhl::mods::Provides(path)) return;
  const auto original = Source(root, path);
  auto entries = Parse(original);
  const Art logo(kWhiteHorizontal);
  const unsigned height = 18 * kArtScale;
  auto art = logo.Draw(unsigned(std::lround(height * logo.aspect())), height, false);

  Find(entries, "64").bytes = RedrawQuad(entries, "64", "65", 128, -0.5f, 0, art, 123, 18);
  // The music label stretches the middle texture between two end caps.
  // Keep those native widths and remove the cyan glow outside the badge.
  for (auto id : {"52", "54", "57"}) {
    auto &part = Find(entries, id);
    auto tex = Unpack(part.bytes);
    auto l = Describe(tex);
    if (l.w != 32 || l.h != 128 || l.max_level || l.format != kDxt5)
      throw std::runtime_error("unexpected ticker label");
    auto badge = Decode(tex, l);
    for (size_t i = 0; i < badge.rgba.size(); i += 4) {
      auto p = badge.rgba.data() + i;
      p[0] = 192; p[1] = 19; p[2] = 46;
      p[3] = uint8_t(std::clamp(3 * int(p[3]) - 480, 0, 255));
    }
    StoreLossless(tex, l, std::move(badge));
    part.bytes = std::move(tex);
  }
  Write(cache / path, Repack(original, entries));
}

// Only 498 x 62 texels of the bar and 24 x 30 of the arrow are visible.
// Keep the arrow in its own movie so the game can hide it on leaf items.
void DrawFocusPixel(uint8_t *p, float x, float y, bool arrow) {
  const auto coverage = [](float distance) { return std::clamp(0.5f - distance, 0.f, 1.f); };
  if (arrow) {
    // Distance to the nearer arm of a chevron, including rounded ends.
    const float dx = x - 16.5f, dy = std::abs(y - 15.f);
    const float t = std::clamp((dy - dx) * 0.5f, 0.f, 10.f);
    p[0] = p[1] = p[2] = 255;
    p[3] = uint8_t(255 * coverage(std::hypot(dx + t, dy - t) - 2.6f));
    return;
  }

  // A light face for native dark labels, with the launcher's angled red accent.
  const float v = std::clamp(y / 62.f, 0.f, 1.f);
  const float edge = std::hypot(std::max(0.f, std::abs(x - 249.f) - 239.f),
                                std::max(0.f, std::abs(y - 31.f) - 21.f)) - 10.f;
  const float cut = x + 0.42f * (y - 31.f);
  const float red = std::max(coverage(x - 5.f), coverage(444.f - cut));
  const float stripe = coverage(std::abs(cut - 435.f) - 2.f);
  const float paper = 255.f - 5.f * v - 18.f * stripe;
  p[0] = uint8_t(std::lerp(paper, 227.f - 39.f * v, red));
  p[1] = uint8_t(std::lerp(paper, 32.f - 20.f * v, red));
  p[2] = uint8_t(std::lerp(paper - 3.f * v, 61.f - 20.f * v, red));
  p[3] = uint8_t(255 * coverage(edge));
}

// Like the press-start art, these shapes address texels, not normalized UVs.
// Double the fill matrix and translation, leaving every vertex in place.
void DrawFocus(std::vector<Entry> &entries, Bytes &texture, Layout layout, bool arrow) {
  auto &shape = Find(entries, arrow ? "38" : "34");
  auto geometry = Unpack(shape.bytes);
  if (layout.w != (arrow ? 32u : 256u) || layout.h != 32 || layout.format != kDxt5 ||
      geometry.size() != 288 || Word(geometry, 4) != 1 ||
      Word(geometry, 0x34) != (arrow ? 36u : 32u) ||
      Word(geometry, 0x40) != 0x3f800000 || Word(geometry, 0x44) || Word(geometry, 0x48) ||
      Word(geometry, 0x4c) != 0x3f800000 || Word(geometry, 0x50) != (arrow ? 0x41400000u : 0u) ||
      Word(geometry, 0x54) != (arrow ? 0x40e00000u : 0u))
    throw std::runtime_error("unexpected menu highlight geometry");
  Store(geometry, 0x40, 0x40000000); // 2x scale on each axis
  Store(geometry, 0x4c, 0x40000000);
  if (arrow) {
    Store(geometry, 0x50, 0x41c00000); // (12, 7) -> (24, 14)
    Store(geometry, 0x54, 0x41600000);
  }
  shape.bytes = std::move(geometry);
  layout.w *= 2;
  layout.h *= 2;
  Store(texture, 0x50, (Word(texture, 0x50) & ~0x3ffffffu) |
                       ((layout.h - 1) << 13) | (layout.w - 1));
  Image img{layout.w, layout.h, Bytes(size_t(layout.w) * layout.h * 4)};
  for (unsigned y = 0; y < img.h; ++y)
    for (unsigned x = 0; x < img.w; ++x)
      DrawFocusPixel(img.at(x, y), x + 0.5f, y + 0.5f, arrow);
  StoreLossless(texture, layout, std::move(img));
}

void Tint(uint8_t *p, Surface surface) {
  const int light = (p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8;
  if (surface == Surface::Accent) {
    p[0] = 227; p[1] = 32; p[2] = 61;
  } else if (surface == Surface::Arena) {
    // Retain a hint of rink blue in the light falling on the ice.
    const int v = (light * 3 + p[2]) / 4;
    p[0] = uint8_t(v); p[1] = uint8_t(v); p[2] = uint8_t(v + (p[2] - v) / 5);
  } else {
    p[0] = p[1] = p[2] = uint8_t(23 + light / 6);
  }
}

// Each DXT5 block has two RGB565 endpoints stored as big-endian words.
// Tint just those words, preserving all alpha, edge detail and blend indices.
void TintDxt5(Bytes &texture, const Layout &layout, Surface surface) {
  for (unsigned y = 0; y < (layout.h + 3) / 4; ++y) {
    for (unsigned x = 0; x < (layout.w + 3) / 4; ++x) {
      const auto colors = layout.data + Tiled(x, y, layout.pitch, 4) + 8;
      for (size_t pos : {colors, colors + 2}) {
        const unsigned v = (texture.at(pos) << 8) | texture.at(pos + 1);
        uint8_t rgb[] = {uint8_t((v >> 11) * 255 / 31), uint8_t(((v >> 5) & 63) * 255 / 63),
                         uint8_t((v & 31) * 255 / 31)};
        Tint(rgb, surface);
        const unsigned tinted = ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
        texture[pos] = uint8_t(tinted >> 8);
        texture[pos + 1] = uint8_t(tinted);
      }
    }
  }
}

#include "native_menu_arena.inc"
#include "native_menu_matchup.inc"
#include "native_menu_navigation.inc"

#include "native_menu_panels.inc"

enum class Detail { None, Frame, FrameTitle, Boot, Menu, Ticker, Arena, Matchup, Controls, Shapes };
Bytes Reskin(const Bytes &original, std::initializer_list<Part> parts, Detail detail = Detail::None) {
  auto entries = Parse(original);
  for (auto [id, surface] : parts) {
    auto &entry = Find(entries, id);
    auto texture = Unpack(entry.bytes);
    const auto layout = Describe(texture);
    if (layout.max_level || layout.w > 2048 || layout.h > 1024 ||
        Word(texture, 8) != texture.size() - 96)
      throw std::runtime_error("unexpected menu texture layout");
    if (surface == Surface::Focus || surface == Surface::Arrow) {
      DrawFocus(entries, texture, layout, surface == Surface::Arrow);
    } else if (layout.format == kDxt5) {
      TintDxt5(texture, layout, surface);
    } else {
      auto image = Decode(texture, layout);
      for (size_t i = 0; i < image.rgba.size(); i += 4)
        Tint(&image.rgba[i], surface);
      Encode(texture, layout, image, 0, 0, layout.w, layout.h);
    }
    entry.bytes = std::move(texture);
  }
  if (detail == Detail::Frame) {
    StylePanel(entries, false);
  } else if (detail == Detail::FrameTitle) {
    StyleFrameTitle(entries);
  } else if (detail == Detail::Boot) {
    // The language selector can also use this background. Leave its lower
    // third clear while the loader moves from the splash to the title.
    auto &entry = Find(entries, "2");
    BootBackground(entry);
  } else if (detail == Detail::Ticker) {
    StyleTicker(entries);
  } else if (detail == Detail::Menu) {
    StyleNavigation(entries);
    for (unsigned id : {7, 10, 13, 44, 47, 50, 53, 66, 94, 101, 122, 126})
      DoubleQuad(entries, id, {id + 1});
    DoubleQuad(entries, 69, {70, 72, 79, 83});
    DoubleQuad(entries, 74, {75, 77, 81, 85});
    DoubleQuad(entries, 91, {92, 97});
  } else if (detail == Detail::Arena) {
    BuildArena(entries);
  } else if (detail == Detail::Matchup) {
    BuildMatchup(entries);
  } else if (detail == Detail::Shapes) {
    for (unsigned id : {2, 4, 7, 16, 18, 20, 22, 25, 66, 74, 79})
      DoubleQuad(entries, id, {id + 1});
  } else if (detail == Detail::Controls) {
    StylePanel(entries, true);
    // Shared buttons, selectors, scrollbars and dialog artwork. Leave the
    // multi-fill shapes and their atlases at the original scale.
    for (unsigned id : {2, 5, 9, 26, 29, 32, 36, 41, 44, 57, 92, 96, 100, 104, 106, 108,
                        118, 129, 132, 135, 139, 142, 145, 148, 151, 157, 160, 163, 167, 170,
                        173, 177, 180, 184, 187, 190, 199, 202, 205, 224, 241, 250, 259, 262,
                        265, 291, 294, 297, 300, 303, 307, 310, 315, 318, 321, 332, 335, 338,
                        341, 344, 362, 375, 379, 382, 385, 389, 420, 423, 426, 434, 437, 440,
                        443, 446, 449, 452, 455})
      DoubleQuad(entries, id, {id + 1});
  }
  return Repack(original, entries);
}

// The cup is a separate movie from the team backdrop. Both its lit and dim
// versions use a 395 x 592 quad, with Play starting around source row 350.
Bytes WithMenuLogo(const Bytes &original, bool dim, const Art &logo) {
  auto entries = Parse(original);
  auto &texture = Find(entries, dim ? "4" : "2");
  auto &shape = Find(entries, dim ? "5" : "3");
  auto data = Unpack(texture.bytes);
  auto layout = Describe(data);
  auto geometry = Unpack(shape.bytes);
  if (layout.format != kDxt5 || layout.w != 512 || layout.h != 1024 || layout.max_level ||
      geometry.size() != 288 || Word(geometry, 4) != 1 ||
      Word(geometry, 0x34) != (dim ? 3u : 1u) || Word(geometry, 0x40) != 0x3f800000 ||
      Word(geometry, 0x44) || Word(geometry, 0x48) || Word(geometry, 0x4c) != 0x3f800000 ||
      Word(geometry, 0x50) || Word(geometry, 0x54))
    throw std::runtime_error("unexpected main menu cup artwork");

  // Sample twice as many texels without moving the original movie or its mask.
  Store(geometry, 0x40, 0x40000000);
  Store(geometry, 0x4c, 0x40000000);
  shape.bytes = std::move(geometry);
  layout.w *= 2;
  layout.h *= 2;
  layout.pitch = layout.w / 4;
  layout.pitch_div32 = layout.w / 32;
  const unsigned size = layout.w * layout.h; // DXT5, one byte per texel
  data.resize(96);
  data.resize(96 + size, 0);
  Store(data, 8, size);
  Store(data, 0x48, (Word(data, 0x48) & ~(0x1ffu << 22)) | (layout.pitch_div32 << 22));
  Store(data, 0x50, (Word(data, 0x50) & ~0x3ffffffu) |
                    ((layout.h - 1) << 13) | (layout.w - 1));
  constexpr unsigned width = 320;
  const unsigned height = unsigned(width / logo.aspect() + 0.5);
  if (!height || height > 600) throw std::runtime_error("unexpected menu logo aspect");
  // The native submenu applies its own fade. Both source textures need white ink.
  auto art = logo.Draw(width, height, true);
  Image image{layout.w, layout.h, Bytes(size_t(size) * 4)};
  const unsigned x = 420 - width / 2, y = 355 - height / 2;
  Over(image, art, x, y);
  Encode(data, layout, image, x, y, x + width, y + height);
  texture.bytes = std::move(data);
  return Repack(original, entries);
}

void PrepareSidebar(const std::filesystem::path &root, const std::filesystem::path &cache) {
  const Art logo(kWhiteStacked);
  for (bool dim : {false, true}) {
    // All 30 stock teams share the same artwork. Encode once per state and
    // link identical generated files where supported. Never link to game data.
    Bytes source, result;
    std::filesystem::path first;
    for (unsigned team = 0; team < 30; ++team) {
      const auto path = "fe/ion/artassets/playermenubackgrounds/" + std::to_string(team) +
                        (dim ? "_1.big" : "_0.big");
      if (nhl::mods::Provides(path)) continue;
      std::error_code ec;
      if (!std::filesystem::is_regular_file(root / path, ec)) continue;
      const auto original = Source(root, path);
      const auto output = cache / path;
      if (first.empty()) {
        source = original;
        result = WithMenuLogo(source, dim, logo);
        Write(output, result);
        first = output;
      } else if (original == source) {
        std::filesystem::create_hard_link(first, output, ec);
        if (ec) Write(output, result);
        else if (g_inputs) g_inputs->push_back(output);
      }
    }
  }
}

bool Prepare(const std::filesystem::path &root, const std::filesystem::path &cache) {
  if (!Enabled()) return true;
  bool complete = true;
  try {
    PrepareTicker(root, cache);
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[native-menu] ticker wordmark kept: {}", e.what());
  }
  try {
    PrepareSidebar(root, cache);
  } catch (const std::exception &e) {
    complete = false;
    REXLOG_WARN("[native-menu] sidebar artwork: {}", e.what());
  }
  auto patch = [&](const char *path, std::initializer_list<Part> parts, Detail detail = Detail::None) {
    try {
      // The main menu already has the RinkSide title in entry 118.
      const auto output = cache / path;
      const auto generated = std::filesystem::exists(output);
      const auto original = generated ? Read(output) : Source(root, path);
      if (nhl::mods::Provides(path)) return;
      Write(output, Reskin(original, parts, detail));
    } catch (const std::exception &e) {
      complete = false;
      REXLOG_WARN("[native-menu] {} kept: {}", path, e.what());
    }
  };
  using enum Surface;
  patch("fe/ion/game/components/menu.big",
        {{"33", Focus}, {"37", Arrow}, {"7", Accent}, {"10", Accent}, {"13", Accent},
         {"50", Accent}, {"66", Panel}, {"69", Panel}, {"74", Panel}, {"126", Panel}}, Detail::Menu);
  const char *speed = std::getenv("NHL_MENU_SPEED");
  if (!speed || std::string_view(speed) != "0")
    patch("fe/ion/game/background/nhlbootflowbackground.big", {}, Detail::Boot);
  patch("fe/ion/game/background/nhlmainmenubackground.big", {}, Detail::Arena);
  patch("fe/ion/game/components/nhlbackgroundmovieplayer.big", {}, Detail::Matchup);
  patch("fe/ion/game/background/nhlshapes.big", {}, Detail::Shapes);
  patch("fe/ion/game/components/nhlmainframe.big", {}, Detail::Frame);
  patch("fe/ion/game/components/nhlmainframetitle.big", {}, Detail::FrameTitle);
  patch("fe/ion/external/ion_sports07/components/stdcontrols.big", {}, Detail::Controls);
  patch("fe/ion/game/background/nhlbluebackgroundcomponents.big", {{"2", Arena}});
  patch("fe/ion/game/background/nhlbackgroundcompressedcomponents.big",
        {{"5", Arena}, {"6", Arena}, {"7", Arena}, {"8", Arena}, {"15", Arena}, {"16", Arena}});
  patch("fe/ion/game/components/nhltickerbackground.big", {}, Detail::Ticker);
  return complete;
}
} // namespace native_menu
