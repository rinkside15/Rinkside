// Pictures that card backgrounds draw, built into the game, decoded with WIC and made textures the first time one is
// drawn: the painted cards' layers (ArtOf; resources CARD_<ID>, shared/assets/card-art) and Piracy Screen's frame
// (PictureOf); also the level badges' emblems (level_badge::ArtOf; BADGE_<TIER>, shared/assets/level-badges). Kept apart from the backgrounds' code so windows.h's macros stay out of it.

#include "online/client/ui/nhl_card_art.h"
#include "online/client/ui/nhl_card_sheet.h"
#include "online/client/ui/nhl_level_badge.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <rex/logging.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/immediate_drawer.h>

namespace nhl::ui::scorer_backgrounds {
namespace {
#include "shared/renderer/core/piracy_screen_jpg.inc"

rex::ui::ImGuiDrawer* g_drawer = nullptr;

// RGBA pixels of an image file in memory; empty when it can't be decoded.
std::vector<uint8_t> Decode(const unsigned char* file, size_t size, int* w, int* h) {
  using Microsoft::WRL::ComPtr;
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> rgba;
  std::vector<uint8_t> out;
  UINT fw = 0, fh = 0;
  if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
      SUCCEEDED(wic->CreateStream(&stream)) &&
      SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(file), DWORD(size))) &&
      SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
      SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&rgba)) &&
      SUCCEEDED(rgba->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                 WICBitmapPaletteTypeCustom)) &&
      SUCCEEDED(rgba->GetSize(&fw, &fh)) && fw && fh) {
    out.resize(size_t(fw) * fh * 4);
    if (FAILED(rgba->CopyPixels(nullptr, fw * 4, UINT(out.size()), out.data()))) out.clear();
  }
  if (SUCCEEDED(com)) CoUninitialize();
  *w = int(fw);
  *h = int(fh);
  return out;
}

struct Made {
  bool tried = false;
  std::unique_ptr<rex::ui::ImmediateTexture> texture;
  int w = 0, h = 0;
};

struct MadeArt {
  std::unique_ptr<rex::ui::ImmediateTexture> back, hero, lit;
  uint32_t dark = 0x0A0C14, light = 0x8090A0;
};

Art ArtFrom(const MadeArt& m) {
  const auto id = [](const std::unique_ptr<rex::ui::ImmediateTexture>& t) { return t ? reinterpret_cast<ImTextureID>(t.get()) : ImTextureID{}; };
  return {id(m.back), id(m.hero), id(m.lit), m.dark, m.light};
}

// The file of a painted card (CARD_<ID>) or a badge (BADGE_<TIER>), from the game's own resources.
std::pair<const unsigned char*, size_t> ArtFile(std::wstring name, const char* id) {
  for (const char* p = id; *p; ++p) name += wchar_t(std::toupper(static_cast<unsigned char>(*p)));
  const HMODULE module = GetModuleHandleW(nullptr);
  const HRSRC found = FindResourceW(module, name.c_str(), MAKEINTRESOURCEW(10));  // RT_RCDATA
  const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
  const void* data = loaded ? LockResource(loaded) : nullptr;
  if (!data) return {nullptr, 0};
  return {static_cast<const unsigned char*>(data), SizeofResource(module, found)};
}
}  // namespace

void SetDrawer(rex::ui::ImGuiDrawer* drawer) {
  if (!g_drawer) g_drawer = drawer;
}

ImTextureID PictureOf(Picture which, ImVec2* size) {
  static Made made[1];
  Made& m = made[int(which)];
  if (!m.tried) {
    rex::ui::ImmediateDrawer* immediate = g_drawer ? g_drawer->immediate_drawer() : nullptr;
    if (!immediate) return ImTextureID{};
    m.tried = true;
    const auto rgba = Decode(kPiracyScreenJpg, sizeof(kPiracyScreenJpg), &m.w, &m.h);
    if (rgba.empty()) {
      REXLOG_WARN("[card-bg] the piracy screen picture didn't decode");
    } else {
      m.texture = immediate->CreateTexture(uint32_t(m.w), uint32_t(m.h), rex::ui::ImmediateTextureFilter::kLinear, false,
                                           rgba.data());
      REXLOG_INFO("[card-bg] piracy screen picture {}x{}", m.w, m.h);
    }
  }
  if (!m.texture) return ImTextureID{};
  if (size) *size = ImVec2(float(m.w), float(m.h));
  return reinterpret_cast<ImTextureID>(m.texture.get());
}

Art ArtOf(const char* id, float height) {
  static std::map<std::pair<std::string, int>, MadeArt> made;
  static int last_frame = -1;
  constexpr int kFull = 256;  // pack.py's height of a layer
  const int halvings = HalvingsFor(height, kFull);
  auto it = made.find({id, halvings});
  if (it == made.end()) {
    rex::ui::ImmediateDrawer* immediate = g_drawer ? g_drawer->immediate_drawer() : nullptr;
    if (!immediate) return {};
    // One a frame: a page full of cards fills in over a few frames instead of stalling one.
    if (last_frame == ImGui::GetFrameCount()) {
      for (int other = 0; other < 3; ++other)  // meanwhile, one made at another size
        if (const auto had = made.find({id, other}); had != made.end()) return ArtFrom(had->second);
      return {};
    }
    last_frame = ImGui::GetFrameCount();
    MadeArt& m = made[{id, halvings}];
    int w = 0, h = 0;
    const auto [file, size] = ArtFile(L"CARD_", id);
    const auto rgba = file ? Decode(file, size, &w, &h) : std::vector<uint8_t>{};
    const Layers layers = SplitSheet(rgba.empty() ? nullptr : rgba.data(), w, h, halvings);
    if (!layers.w) {
      REXLOG_WARN("[card-bg] {}: its picture is missing or didn't decode ({} bytes, {}x{})", id, size, w, h);
      return {};
    }
    const auto texture = [&](const std::vector<uint8_t>& px) {
      return px.empty() ? nullptr
                        : immediate->CreateTexture(uint32_t(layers.w), uint32_t(layers.h), rex::ui::ImmediateTextureFilter::kLinear, false, px.data());
    };
    m.back = texture(layers.back), m.hero = texture(layers.hero), m.lit = texture(layers.lit);
    m.dark = layers.dark, m.light = layers.light;
    REXLOG_INFO("[card-bg] {}: picture {}x{}{}{}", id, layers.w, layers.h, m.hero ? ", hero" : "", m.lit ? ", lit" : "");
    return ArtFrom(m);
  }
  return ArtFrom(it->second);
}

}  // namespace nhl::ui::scorer_backgrounds

namespace nhl::ui::level_badge {

ImTextureID ArtOf(const char* tier, float diameter) {
  using namespace scorer_backgrounds;
  static std::map<std::pair<std::string, int>, Made> made;
  const int halvings = HalvingsFor(diameter, 512);  // badge_pack.py's width
  Made& m = made[{tier, halvings}];
  if (!m.tried) {
    rex::ui::ImmediateDrawer* immediate = g_drawer ? g_drawer->immediate_drawer() : nullptr;
    if (!immediate) return ImTextureID{};
    m.tried = true;
    const auto [file, size] = ArtFile(L"BADGE_", tier);
    auto rgba = file ? Decode(file, size, &m.w, &m.h) : std::vector<uint8_t>{};
    if (rgba.empty() || m.w != 512 || m.h != 640) {
      REXLOG_WARN("[level-badge] {}: its picture is missing or didn't decode ({} bytes, {}x{})", tier, size, m.w, m.h);
      return ImTextureID{};
    }
    rgba = Shrunk(rgba, m.w, m.h, halvings);
    m.w >>= halvings, m.h >>= halvings;
    m.texture = immediate->CreateTexture(uint32_t(m.w), uint32_t(m.h), rex::ui::ImmediateTextureFilter::kLinear, false, rgba.data());
    REXLOG_INFO("[level-badge] {}: picture {}x{}", tier, m.w, m.h);
  }
  return m.texture ? reinterpret_cast<ImTextureID>(m.texture.get()) : ImTextureID{};
}

}  // namespace nhl::ui::level_badge
