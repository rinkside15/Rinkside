// Pictures that card backgrounds draw (online/client/ui/nhl_scorer_backgrounds.h, PictureOf): built into
// the game, decoded with WIC and made a texture the first time one is drawn. Kept apart from
// nhl_scorer_backgrounds.cpp so windows.h's macros stay out of the backgrounds' code.

#include "online/client/ui/nhl_scorer_backgrounds.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <memory>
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

}  // namespace nhl::ui::scorer_backgrounds
