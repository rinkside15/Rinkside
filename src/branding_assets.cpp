#include "branding.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <rex/logging.h>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
namespace nhl::branding {
namespace {
using Bytes = std::vector<uint8_t>;
using Microsoft::WRL::ComPtr;

uint32_t Word(std::span<const uint8_t> b, size_t p) {
  if (p > b.size() || b.size() - p < 4)
    throw std::runtime_error("truncated BIG word");
  return (uint32_t(b[p]) << 24) | (uint32_t(b[p + 1]) << 16) |
         (uint32_t(b[p + 2]) << 8) | b[p + 3];
}
void Store(Bytes &b, size_t p, uint32_t value) {
  for (int i = 3; i >= 0; --i) {
    b.at(p + i) = uint8_t(value);
    value >>= 8;
  }
}
Bytes Read(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file || file.tellg() < 0 || file.tellg() > 4 * 1024 * 1024)
    throw std::runtime_error("missing or oversized logo template");
  Bytes bytes(size_t(file.tellg()));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char *>(bytes.data()), bytes.size()))
    throw std::runtime_error("logo template read failed");
  return bytes;
}
Bytes Unpack(std::span<const uint8_t> input) {
  if (input.size() < 5 || input[0] != 0x10 || input[1] != 0xFB)
    return Bytes(input.begin(), input.end());
  const size_t expected =
      (size_t(input[2]) << 16) | (size_t(input[3]) << 8) | input[4];
  if (expected > 4 * 1024 * 1024)
    throw std::runtime_error("oversized RefPack logo");
  Bytes out;
  out.reserve(expected);
  size_t p = 5;
  auto byte = [&]() {
    if (p == input.size())
      throw std::runtime_error("truncated RefPack logo");
    return unsigned(input[p++]);
  };
  while (p < input.size()) {
    unsigned c = byte(), literals, count = 0, distance = 0;
    bool stop = false;
    if (c >= 0xFC) {
      literals = c & 3;
      stop = true;
    } else if (c >= 0xE0)
      literals = ((c & 31) << 2) + 4;
    else if (c >= 0xC0) {
      unsigned a = byte(), b = byte(), d = byte();
      literals = c & 3;
      count = ((c & 12) << 6) + d + 5;
      distance = ((c & 16) << 12) + (a << 8) + b + 1;
    } else if (c >= 0x80) {
      unsigned a = byte(), b = byte();
      literals = a >> 6;
      count = (c & 63) + 4;
      distance = ((a & 63) << 8) + b + 1;
    } else {
      unsigned a = byte();
      literals = c & 3;
      count = ((c & 28) >> 2) + 3;
      distance = ((c & 96) << 3) + a + 1;
    }
    if (literals > input.size() - p || out.size() + literals + count > expected)
      throw std::runtime_error("invalid RefPack logo lengths");
    for (unsigned i = 0; i < literals; ++i)
      out.push_back(input[p++]);
    if (count && distance > out.size())
      throw std::runtime_error("invalid RefPack back reference");
    for (unsigned i = 0; i < count; ++i)
      out.push_back(out[out.size() - distance]);
    if (stop) {
      if (out.size() != expected)
        throw std::runtime_error("short RefPack logo");
      return out;
    }
  }
  throw std::runtime_error("unterminated RefPack logo");
}
Bytes Pack(std::span<const uint8_t> input) {
  Bytes out = {0x10, 0xFB, uint8_t(input.size() >> 16),
               uint8_t(input.size() >> 8), uint8_t(input.size())};
  size_t pos = 0;
  while (input.size() - pos >= 4) {
    const auto count = std::min(size_t(112), (input.size() - pos) & ~size_t(3));
    out.push_back(uint8_t(0xE0 | ((count - 4) >> 2)));
    out.insert(out.end(), input.begin() + pos, input.begin() + pos + count);
    pos += count;
  }
  out.push_back(uint8_t(0xFC | (input.size() - pos)));
  out.insert(out.end(), input.begin() + pos, input.end());
  return out;
}
struct Entry {
  std::string name;
  Bytes bytes;
  size_t directory;
  bool marker;
};
std::vector<Entry> Parse(const Bytes &input) {
  if (input.size() < 16 || Word(input, 0) != 0x42494746 || Word(input, 8) > 256)
    throw std::runtime_error("unsupported BIG logo template");
  std::vector<Entry> entries;
  size_t p = 16;
  for (unsigned i = 0; i < Word(input, 8); ++i) {
    const size_t off = Word(input, p), size = Word(input, p + 4), directory = p;
    p += 8;
    std::string name;
    while (p < input.size() && input[p] && name.size() < 32)
      name += char(input[p++]);
    if (p == input.size() || input[p++])
      throw std::runtime_error("invalid BIG name");
    if (off > input.size() || size > input.size() - off)
      throw std::runtime_error("invalid BIG bounds");
    entries.push_back({name,
                       Bytes(input.begin() + off, input.begin() + off + size),
                       directory, size == 0});
  }
  if (p > Word(input, 12))
    throw std::runtime_error("unexpected BIG directory size");
  return entries;
}
Bytes Resource(unsigned id) {
  auto module = GetModuleHandleW(nullptr);
  auto resource =
      FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
  if (!resource)
    throw std::runtime_error("Rinkside texture resource missing");
  const auto size = SizeofResource(module, resource);
  const auto data = static_cast<const uint8_t *>(
      LockResource(LoadResource(module, resource)));
  if (!data || (size != 512 * 512 && size != 512 * 256))
    throw std::runtime_error("Rinkside BC3 resource size invalid");
  return Bytes(data, data + size);
}
// Byte offset of element (x, y) in an Xbox 360 tiled 2D texture: pitch in
// elements (blocks for DXT), 2^log2_bytes bytes per element. Same equation as
// the SDK's texture_util::GetTiledOffset2D.
size_t Tiled(unsigned x, unsigned y, unsigned pitch, unsigned log2_bytes) {
  const auto macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (log2_bytes + 7);
  const auto micro = ((x & 7) + ((y & 6) << 2)) << log2_bytes;
  const auto o = macro + ((micro & ~15u) << 1) + (micro & 15) +
                 ((y & 8) << (3 + log2_bytes)) + ((y & 1) << 4);
  return ((o & ~511u) << 3) + ((o & 448) << 2) + (o & 63) + ((y & 16) << 7) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}
Bytes Repack(const Bytes &original, const std::vector<Entry> &entries) {
  const auto first = Word(original, 16);
  if (first < Word(original, 12) || first > 4096 || first > original.size())
    throw std::runtime_error("invalid title directory");
  Bytes out(original.begin(), original.begin() + first);
  for (const auto &entry : entries) {
    out.resize((out.size() + 63) & ~size_t(63), 0);
    Store(out, entry.directory, uint32_t(out.size()));
    Store(out, entry.directory + 4, uint32_t(entry.bytes.size()));
    out.insert(out.end(), entry.bytes.begin(), entry.bytes.end());
  }
  const uint32_t size = uint32_t(out.size() - 16);
  for (unsigned i = 0; i < 4; ++i)
    out[4 + i] = uint8_t(size >> (8 * i));
  return out;
}
Bytes Replace(const Bytes &original, const Bytes &blocks, const char *key,
              unsigned height) {
  auto entries = Parse(original);
  bool replaced = false;
  for (auto &entry : entries)
    if (entry.name == key && !entry.marker) {
      auto texture = Unpack(entry.bytes);
      if (texture.size() != 96 + 512 * height ||
          Word(texture, 0) != 0x58505232 || texture[79] != 0x54 ||
          Word(texture, 80) != ((height - 1) << 13 | 511))
        throw std::runtime_error("unsupported title XPR2 layout");
      for (unsigned y = 0; y < height / 4; ++y)
        for (unsigned x = 0; x < 128; ++x) {
          const size_t src = (y * 128 + x) * 16,
                       dst = 96 + Tiled(x, y, 128, 4);
          for (unsigned i = 0; i < 16; i += 2) {
            texture.at(dst + i) = blocks.at(src + i + 1);
            texture.at(dst + i + 1) = blocks.at(src + i);
          }
        }
      entry.bytes = std::move(texture);
      replaced = true;
    }
  if (!replaced)
    throw std::runtime_error("title texture entry missing");
  if (height == 512)
    for (auto &entry : entries)
      if (entry.name == "1") {
        auto constants = Unpack(entry.bytes);
        const std::string field = "TitleScreen_Copyright";
        auto found = std::search(constants.begin(), constants.end(),
                                 field.begin(), field.end());
        if (found == constants.end())
          throw std::runtime_error("title copyright binding not found");
        std::fill(found, found + field.size(), 0);
        // Leave the copyright field and logo bindings independent. An empty
        // localization key resolves to empty text.
        entry.bytes = Pack(constants);
      }
  return Repack(original, entries);
}
// The EA SPORTS logo movie between LEGAL and PRESS START is the only entry
// GeneralHelpers.UpdateBootflowMoviePaths stores in _global.BOOTFLOW_MOVIES.
// Renaming that constant (same length) leaves BOOTFLOW_MOVIES unset, so the
// bootflow takes its own "no bootflow movies" path straight to PRESS START.
Bytes WithoutIntroMovie(const Bytes &original) {
  auto entries = Parse(original);
  const std::string from("BOOTFLOW_MOVIES\0", 16), to("BOOTFLOW_MOVIEX\0", 16);
  bool replaced = false;
  for (auto &entry : entries)
    if (entry.name == "1" && !entry.marker) {
      auto constants = Unpack(entry.bytes);
      auto found = std::search(constants.begin(), constants.end(), from.begin(),
                               from.end());
      if (found == constants.end() ||
          std::search(found + 1, constants.end(), from.begin(), from.end()) !=
              constants.end())
        throw std::runtime_error("bootflow movie binding not found");
      std::copy(to.begin(), to.end(), found);
      entry.bytes = Pack(constants);
      replaced = true;
    }
  if (!replaced)
    throw std::runtime_error("bootflow helper constants missing");
  return Repack(original, entries);
}

void Write(const std::filesystem::path &output, const Bytes &bytes);

// --- EA logos in menus and broadcast overlays --------------------------------
// Each slot is one XPR2 texture inside a frontend BIG. The EA art in it is
// erased and the RinkSide art is drawn into the same footprint (the opaque
// bounding box of the original), so animations built from several frames,
// like the spinning roundels, keep their motion.
struct Image {
  unsigned w = 0, h = 0;
  Bytes rgba; // straight alpha
  uint8_t *at(unsigned x, unsigned y) { return &rgba[(size_t(y) * w + x) * 4]; }
};
void Check(HRESULT hr) {
  if (FAILED(hr))
    throw std::runtime_error("RinkSide art decode failed");
}
class Art {
public:
  explicit Art(unsigned resource) {
    auto module = GetModuleHandleW(nullptr);
    const auto found =
        FindResourceW(module, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
    if (!found)
      throw std::runtime_error("RinkSide art resource missing");
    const DWORD length = SizeofResource(module, found);
    auto data = static_cast<BYTE *>(LockResource(LoadResource(module, found)));
    if (!data || !length)
      throw std::runtime_error("invalid RinkSide art resource");
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                           CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory_)));
    ComPtr<IWICStream> stream;
    Check(factory_->CreateStream(&stream));
    Check(stream->InitializeFromMemory(data, length));
    ComPtr<IWICBitmapDecoder> decoder;
    Check(factory_->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder));
    ComPtr<IWICBitmapFrameDecode> frame;
    Check(decoder->GetFrame(0, &frame));
    ComPtr<IWICFormatConverter> converter;
    Check(factory_->CreateFormatConverter(&converter));
    Check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPRGBA,
                                WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom));
    // The art carries a faint, nearly transparent haze around the logo that
    // would darken whatever it is drawn over: clear it. Then trim the
    // transparent margin so the art's own edges meet the footprint.
    UINT w, h;
    Check(converter->GetSize(&w, &h));
    pixels_.resize(size_t(w) * h * 4);
    Check(converter->CopyPixels(nullptr, w * 4, UINT(pixels_.size()), pixels_.data()));
    for (size_t i = 0; i < pixels_.size(); i += 4)
      if (pixels_[i + 3] <= 24)
        std::fill_n(&pixels_[i], 4, uint8_t(0));
    const auto &all = pixels_;
    WICRect box{INT(w), INT(h), 0, 0};
    for (UINT y = 0; y < h; ++y)
      for (UINT x = 0; x < w; ++x)
        if (all[(size_t(y) * w + x) * 4 + 3] > 24) {
          box.X = std::min(box.X, INT(x));
          box.Y = std::min(box.Y, INT(y));
          box.Width = std::max(box.Width, INT(x) + 1);
          box.Height = std::max(box.Height, INT(y) + 1);
        }
    if (box.Width <= box.X)
      throw std::runtime_error("RinkSide art is empty");
    box.Width -= box.X;
    box.Height -= box.Y;
    ComPtr<IWICBitmap> bitmap;
    Check(factory_->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPRGBA, w * 4,
                                           UINT(pixels_.size()), pixels_.data(),
                                           &bitmap));
    ComPtr<IWICBitmapClipper> clipper;
    Check(factory_->CreateBitmapClipper(&clipper));
    Check(clipper->Initialize(bitmap.Get(), &box));
    source_ = clipper;
    width_ = unsigned(box.Width);
    height_ = unsigned(box.Height);
  }
  double aspect() const { return double(width_) / height_; }
  Image Draw(unsigned w, unsigned h, bool white) const {
    ComPtr<IWICBitmapScaler> scaler;
    Check(factory_->CreateBitmapScaler(&scaler));
    Check(scaler->Initialize(source_.Get(), w, h, WICBitmapInterpolationModeFant));
    // The scaler may hand back its own channel order (BGRA); pin it to RGBA.
    ComPtr<IWICFormatConverter> rgba;
    Check(factory_->CreateFormatConverter(&rgba));
    Check(rgba->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPRGBA,
                           WICBitmapDitherTypeNone, nullptr, 0,
                           WICBitmapPaletteTypeCustom));
    Image out{w, h, Bytes(size_t(w) * h * 4)};
    Check(rgba->CopyPixels(nullptr, w * 4, UINT(out.rgba.size()), out.rgba.data()));
    for (size_t i = 0; i < out.rgba.size(); i += 4) {
      const unsigned a = out.rgba[i + 3];
      for (unsigned c = 0; c < 3; ++c)
        out.rgba[i + c] =
            white ? 255 : uint8_t(a ? std::min(255u, out.rgba[i + c] * 255 / a) : 0);
    }
    return out;
  }

private:
  ComPtr<IWICImagingFactory> factory_;
  ComPtr<IWICBitmapSource> source_;
  Bytes pixels_; // premultiplied RGBA, haze cleared
  unsigned width_ = 0, height_ = 0;
};

// Xenos texture formats handled here (fetch constant dword 1, low 6 bits).
constexpr unsigned kDxt1 = 0x12, kDxt5 = 0x14, kArgb = 0x06;
struct Layout {
  unsigned format;
  size_t data;          // offset of the base level in the buffer
  unsigned w, h, pitch; // pitch in elements (4x4 blocks for DXT)
  unsigned bytes() const { return format == kDxt1 ? 8 : format == kDxt5 ? 16 : 4; }
  unsigned log2_bytes() const { return format == kDxt1 ? 3 : format == kDxt5 ? 4 : 2; }
  bool blocks() const { return format != kArgb; }
};
// From the texture fetch constant whose dword 0 is at `fetch`.
Layout FromFetch(const Bytes &t, size_t fetch, size_t data) {
  const uint32_t d0 = Word(t, fetch), d1 = Word(t, fetch + 4), d2 = Word(t, fetch + 8);
  const unsigned format = d1 & 0x3F, endian = (d1 >> 6) & 3;
  if (!(d0 >> 31) || !(((format == kDxt1 || format == kDxt5) && endian == 1) ||
                       (format == kArgb && endian == 2)))
    throw std::runtime_error("unsupported texture format");
  Layout l{format, data, (d2 & 0x1FFF) + 1, ((d2 >> 13) & 0x1FFF) + 1, 0};
  const unsigned wide = l.blocks() ? (l.w + 3) / 4 : l.w;
  l.pitch = std::max(((d0 >> 22) & 0x1FF) * 32 / (l.blocks() ? 4 : 1), (wide + 31) & ~31u);
  return l;
}
Layout Describe(const Bytes &t) {
  if (t.size() < 96 || Word(t, 0) != 0x58505232 || Word(t, 4) != 84)
    throw std::runtime_error("not an XPR2 texture");
  return FromFetch(t, 0x48, 96);
}
// DXT blocks are stored with their 16-bit words byte-swapped (endian 8in16).
// `a` is the DXT5 alpha half (nullptr for DXT1), `c` the colour half.
void DecodeBlock(const uint8_t *a, const uint8_t *c, Image &img, unsigned bx,
                 unsigned by) {
  uint8_t alpha[8] = {255, 255, 255, 255, 255, 255, 255, 255};
  uint64_t ai = 0;
  if (a) {
    alpha[0] = a[0], alpha[1] = a[1];
    for (unsigned i = 2; i < 8; ++i)
      alpha[i] = alpha[0] > alpha[1]
                     ? uint8_t(((8 - i) * alpha[0] + (i - 1) * alpha[1]) / 7)
                     : i < 6 ? uint8_t(((6 - i) * alpha[0] + (i - 1) * alpha[1]) / 5)
                             : uint8_t(i == 6 ? 0 : 255);
    for (unsigned i = 0; i < 6; ++i)
      ai |= uint64_t(a[2 + i]) << (8 * i);
  }
  uint8_t color[4][3];
  unsigned ends[2];
  for (unsigned e = 0; e < 2; ++e) {
    const unsigned v = ends[e] = c[2 * e] | (c[1 + 2 * e] << 8);
    color[e][0] = uint8_t((v >> 11) * 255 / 31);
    color[e][1] = uint8_t(((v >> 5) & 63) * 255 / 63);
    color[e][2] = uint8_t((v & 31) * 255 / 31);
  }
  const bool three = !a && ends[0] <= ends[1]; // DXT1 3-colour + transparent mode
  for (unsigned k = 0; k < 3; ++k) {
    color[2][k] = uint8_t(three ? (color[0][k] + color[1][k]) / 2
                                : (2 * color[0][k] + color[1][k]) / 3);
    color[3][k] = uint8_t(three ? 0 : (color[0][k] + 2 * color[1][k]) / 3);
  }
  const uint32_t ci = c[4] | (c[5] << 8) | (c[6] << 16) | (uint32_t(c[7]) << 24);
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
    if (x >= img.w || y >= img.h)
      continue;
    auto p = img.at(x, y);
    const unsigned index = (ci >> (2 * i)) & 3;
    std::copy_n(color[index], 3, p);
    p[3] = three && index == 3 ? 0 : alpha[(ai >> (3 * i)) & 7];
  }
}
// Always the 4-colour mode, so DXT1 output is opaque.
void EncodeBlock(Image &img, unsigned bx, unsigned by, uint8_t *a, uint8_t *b) {
  float px[16][4] = {};
  float mean[3] = {}, weight = 0;
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned x = std::min(bx * 4 + (i & 3), img.w - 1),
                   y = std::min(by * 4 + (i >> 2), img.h - 1);
    const auto p = img.at(x, y);
    for (unsigned c = 0; c < 4; ++c)
      px[i][c] = p[c];
    const float w = p[3] ? 1.f : 0.f;
    for (unsigned c = 0; c < 3; ++c)
      mean[c] += px[i][c] * w;
    weight += w;
  }
  // Alpha: 8 interpolated levels between the block's extremes.
  if (a) {
    float amin = 255, amax = 0;
    for (auto &p : px)
      amin = std::min(amin, p[3]), amax = std::max(amax, p[3]);
    a[0] = uint8_t(amax);
    a[1] = uint8_t(amin);
    uint64_t ai = 0;
    for (unsigned i = 0; i < 16 && amax > amin; ++i) {
      const float t = (amax - px[i][3]) / (amax - amin) * 7;
      const unsigned step = unsigned(t + 0.5f);
      const unsigned index = step == 0 ? 0 : step == 7 ? 1 : step + 1;
      ai |= uint64_t(index) << (3 * i);
    }
    for (unsigned i = 0; i < 6; ++i)
      a[2 + i] = uint8_t(ai >> (8 * i));
  }
  // Colour: endpoints at the extremes along the principal axis.
  for (auto &m : mean)
    m = weight ? m / weight : 0;
  float axis[3] = {1, 1, 1}, cov[6] = {};
  for (auto &p : px)
    if (p[3]) {
      const float d[3] = {p[0] - mean[0], p[1] - mean[1], p[2] - mean[2]};
      cov[0] += d[0] * d[0], cov[1] += d[0] * d[1], cov[2] += d[0] * d[2];
      cov[3] += d[1] * d[1], cov[4] += d[1] * d[2], cov[5] += d[2] * d[2];
    }
  for (unsigned k = 0; k < 8; ++k) {
    const float n[3] = {cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                        cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                        cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
    const float len = std::max({std::abs(n[0]), std::abs(n[1]), std::abs(n[2])});
    if (len < 1e-3f)
      break;
    for (unsigned c = 0; c < 3; ++c)
      axis[c] = n[c] / len;
  }
  float lo = 1e9f, hi = -1e9f;
  for (auto &p : px)
    if (p[3]) {
      const float t = (p[0] - mean[0]) * axis[0] + (p[1] - mean[1]) * axis[1] +
                      (p[2] - mean[2]) * axis[2];
      lo = std::min(lo, t), hi = std::max(hi, t);
    }
  if (lo > hi)
    lo = hi = 0;
  auto pack = [&](float t) {
    unsigned v[3];
    for (unsigned c = 0; c < 3; ++c)
      v[c] = unsigned(std::clamp(mean[c] + axis[c] * t, 0.f, 255.f));
    return uint16_t(((v[0] * 31 + 127) / 255) << 11 | ((v[1] * 63 + 127) / 255) << 5 |
                    (v[2] * 31 + 127) / 255);
  };
  uint16_t c0 = pack(hi), c1 = pack(lo);
  if (c0 < c1)
    std::swap(c0, c1);
  b[0] = uint8_t(c0), b[1] = uint8_t(c0 >> 8), b[2] = uint8_t(c1), b[3] = uint8_t(c1 >> 8);
  uint8_t palette[4][3];
  const uint16_t ends[2] = {c0, c1};
  for (unsigned e = 0; e < 2; ++e) {
    palette[e][0] = uint8_t((ends[e] >> 11) * 255 / 31);
    palette[e][1] = uint8_t(((ends[e] >> 5) & 63) * 255 / 63);
    palette[e][2] = uint8_t((ends[e] & 31) * 255 / 31);
  }
  for (unsigned c = 0; c < 3; ++c) {
    palette[2][c] = uint8_t((2 * palette[0][c] + palette[1][c]) / 3);
    palette[3][c] = uint8_t((palette[0][c] + 2 * palette[1][c]) / 3);
  }
  uint32_t ci = 0;
  for (unsigned i = 0; i < 16 && c0 != c1; ++i) {
    unsigned best = 0;
    float best_d = 1e9f;
    for (unsigned k = 0; k < 4; ++k) {
      float d = 0;
      for (unsigned c = 0; c < 3; ++c)
        d += (px[i][c] - palette[k][c]) * (px[i][c] - palette[k][c]);
      if (d < best_d)
        best_d = d, best = k;
    }
    ci |= best << (2 * i);
  }
  for (unsigned i = 0; i < 4; ++i)
    b[4 + i] = uint8_t(ci >> (8 * i));
}
Image Decode(const Bytes &t, const Layout &l) {
  Image img{l.w, l.h, Bytes(size_t(l.w) * l.h * 4)};
  if (l.blocks()) {
    for (unsigned by = 0; by < (l.h + 3) / 4; ++by)
      for (unsigned bx = 0; bx < (l.w + 3) / 4; ++bx) {
        const size_t off = l.data + Tiled(bx, by, l.pitch, l.log2_bytes());
        uint8_t block[16];
        for (unsigned i = 0; i < l.bytes(); i += 2)
          block[i] = t.at(off + i + 1), block[i + 1] = t.at(off + i);
        if (l.format == kDxt5)
          DecodeBlock(block, block + 8, img, bx, by);
        else
          DecodeBlock(nullptr, block, img, bx, by);
      }
  } else {
    for (unsigned y = 0; y < l.h; ++y)
      for (unsigned x = 0; x < l.w; ++x) {
        const size_t off = l.data + Tiled(x, y, l.pitch, 2);
        auto p = img.at(x, y);
        p[0] = t.at(off + 1), p[1] = t.at(off + 2), p[2] = t.at(off + 3);
        p[3] = t.at(off);
      }
  }
  return img;
}
// Re-encodes only the elements inside [x0, x1) x [y0, y1) (texels).
void Encode(Bytes &t, const Layout &l, Image &img, unsigned x0, unsigned y0,
            unsigned x1, unsigned y1) {
  if (l.blocks()) {
    for (unsigned by = y0 / 4; by < std::min((y1 + 3) / 4, (l.h + 3) / 4); ++by)
      for (unsigned bx = x0 / 4; bx < std::min((x1 + 3) / 4, (l.w + 3) / 4); ++bx) {
        const size_t off = l.data + Tiled(bx, by, l.pitch, l.log2_bytes());
        uint8_t block[16];
        if (l.format == kDxt5)
          EncodeBlock(img, bx, by, block, block + 8);
        else
          EncodeBlock(img, bx, by, nullptr, block);
        for (unsigned i = 0; i < l.bytes(); i += 2)
          t.at(off + i) = block[i + 1], t.at(off + i + 1) = block[i];
      }
  } else {
    for (unsigned y = y0; y < std::min(y1, l.h); ++y)
      for (unsigned x = x0; x < std::min(x1, l.w); ++x) {
        const size_t off = l.data + Tiled(x, y, l.pitch, 2);
        const auto p = img.at(x, y);
        t.at(off) = p[3], t.at(off + 1) = p[0], t.at(off + 2) = p[1],
        t.at(off + 3) = p[2];
      }
  }
}

enum ArtId { kEmblem, kWordmark, kTitle };
enum class Fit {
  kStretch, // fill the EA art's footprint exactly (roundels, spin frames)
  kContain, // keep the art's proportions inside the footprint
  kPanel,   // keep the footprint's shape and colour, art inside it
  kBackdrop, // logo baked into an opaque picture: refill the clip from its
             // border, art inside it
};
struct Slot {
  const char *archive, *entry;
  ArtId art;
  Fit fit;
  bool white = false;   // single-colour art for single-colour originals
  unsigned clip[4] = {}; // x0, y0, x1, y1: only this part holds the logo
};
constexpr const char *kPause = "fe/ion/game/components/dataviz/pausemenuheader.big",
                     *kMatchup = "fe/ion/game/components/nhlmatchuppanel.big",
                     *kScore17 = "fe/ion/game/overlays/overlay_17.big",
                     *kScore27 = "fe/ion/game/overlays/overlay_27.big",
                     *kSave = "rendering/boot/texlib_3.rx2";
const Slot kSlots[] = {
    {"fe/ion/external/ion_sports07/components/ticker/logo/logo_ea.big", "3", kEmblem, Fit::kStretch},
    {"fe/ion/external/ion_sports07/components/ticker/logo/logo_ea.big", "7", kEmblem, Fit::kStretch},
    {"fe/ion/external/ion_sports07/components/stdticker.big", "64", kWordmark, Fit::kContain},
    {kPause, "111", kEmblem, Fit::kStretch}, {kPause, "119", kEmblem, Fit::kStretch},
    {kPause, "123", kEmblem, Fit::kStretch}, {kPause, "127", kEmblem, Fit::kStretch},
    {kPause, "131", kEmblem, Fit::kStretch}, {kPause, "135", kEmblem, Fit::kStretch},
    {kPause, "139", kEmblem, Fit::kStretch}, {kPause, "141", kEmblem, Fit::kStretch},
    {kMatchup, "44", kEmblem, Fit::kStretch}, {kMatchup, "52", kEmblem, Fit::kStretch},
    {kMatchup, "56", kEmblem, Fit::kStretch}, {kMatchup, "60", kEmblem, Fit::kStretch},
    {kMatchup, "64", kEmblem, Fit::kStretch}, {kMatchup, "68", kEmblem, Fit::kStretch},
    {kMatchup, "72", kEmblem, Fit::kStretch}, {kMatchup, "74", kEmblem, Fit::kStretch},
    {kScore17, "42", kEmblem, Fit::kStretch}, {kScore17, "45", kEmblem, Fit::kStretch},
    {kScore17, "47", kEmblem, Fit::kStretch}, {kScore17, "50", kEmblem, Fit::kStretch},
    {kScore17, "54", kEmblem, Fit::kStretch}, {kScore17, "58", kEmblem, Fit::kStretch},
    {kScore17, "61", kEmblem, Fit::kStretch}, {kScore17, "63", kEmblem, Fit::kStretch},
    {"fe/ion/game/overlays/overlay_23.big", "22", kEmblem, Fit::kStretch},
    {kScore27, "93", kEmblem, Fit::kStretch}, {kScore27, "96", kEmblem, Fit::kStretch},
    {kScore27, "98", kEmblem, Fit::kStretch}, {kScore27, "101", kEmblem, Fit::kStretch},
    {kScore27, "105", kEmblem, Fit::kStretch}, {kScore27, "109", kEmblem, Fit::kStretch},
    {kScore27, "112", kEmblem, Fit::kStretch}, {kScore27, "114", kEmblem, Fit::kStretch},
    {"fe/ion/game/overlays/overlay_33.big", "43", kWordmark, Fit::kPanel},
    {"fe/ion/game/screens/playnow/loadingscreen/loadingscreenhub.big", "59", kEmblem, Fit::kStretch},
    {"fe/ion/game/screens/playnow/loadingscreen/subscreens/subscreendynamicmsg.big", "15", kTitle, Fit::kContain},
    {"fe/ion/online/components/gameinfocomponent.big", "13", kEmblem, Fit::kContain, true, {0, 0, 95, 95}},
    // Boot splash shown before language select (16:9 and 4:3, two copies
    // each), and the save/load indicator. Entries of a .rx2 are its rasters
    // in dictionary order.
    {"rendering/boot/texlib_0.rx2", "0", kTitle, Fit::kBackdrop, false, {416, 148, 868, 476}},
    {"rendering/boot/texlib_5.rx2", "0", kTitle, Fit::kBackdrop, false, {416, 148, 868, 476}},
    {"rendering/boot/texlib_1.rx2", "0", kTitle, Fit::kBackdrop, false, {152, 92, 488, 336}},
    {"rendering/boot/texlib_6.rx2", "0", kTitle, Fit::kBackdrop, false, {152, 92, 488, 336}},
    {kSave, "0", kTitle, Fit::kBackdrop, false, {0, 0, 160, 176}},
    {kSave, "1", kEmblem, Fit::kStretch, true}, {kSave, "2", kEmblem, Fit::kStretch, true},
    {kSave, "3", kEmblem, Fit::kStretch, true}, {kSave, "4", kEmblem, Fit::kStretch, true},
    {kSave, "5", kEmblem, Fit::kStretch, true}, {kSave, "6", kEmblem, Fit::kStretch, true},
};

void Over(Image &dst, const Image &src, unsigned x0, unsigned y0) {
  for (unsigned y = 0; y < src.h && y0 + y < dst.h; ++y)
    for (unsigned x = 0; x < src.w && x0 + x < dst.w; ++x) {
      const auto s = &src.rgba[(size_t(y) * src.w + x) * 4];
      auto d = dst.at(x0 + x, y0 + y);
      const unsigned sa = s[3], da = d[3] * (255 - sa) / 255, a = sa + da;
      for (unsigned c = 0; c < 3; ++c)
        d[c] = uint8_t(a ? (s[c] * sa + d[c] * da) / a : 0);
      d[3] = uint8_t(a);
    }
}
// Reflects i into [lo, hi) (bouncing off both ends).
unsigned Fold(int i, int lo, int hi) {
  const int n = hi - lo, period = 2 * n;
  int k = ((i - lo) % period + period) % period;
  return unsigned(lo + (k < n ? k : period - 1 - k));
}
// Erases the rectangle of a soft picture (clouds): fills it with the picture
// mirrored in from its left and right, cross-faded, then adds a Coons patch
// of the edge mismatch so the fill meets the surrounding pixels exactly on all
// four edges while keeping their texture.
void FillFromSides(Image &img, unsigned x0, unsigned y0, unsigned x1, unsigned y1) {
  if (x0 == 0 || x1 >= img.w)
    throw std::runtime_error("backdrop rectangle touches the edge");
  const unsigned w = x1 - x0, h = y1 - y0;
  std::vector<float> fill(size_t(w) * h * 4);
  for (unsigned y = y0; y < y1; ++y)
    for (unsigned x = x0; x < x1; ++x) {
      const float u = (x - x0 + 0.5f) / w;
      const auto l = img.at(Fold(int(2 * x0) - 1 - int(x), 0, int(x0)), y),
                 r = img.at(Fold(int(2 * x1) - 1 - int(x), int(x1), int(img.w)), y);
      for (unsigned c = 0; c < 4; ++c)
        fill[((y - y0) * w + x - x0) * 4 + c] = (1 - u) * l[c] + u * r[c];
    }
  // Mismatch along each edge, taken before any correction is applied.
  auto miss = [&](unsigned x, unsigned y, unsigned c) {
    return float(img.at(x, y)[c]) - fill[((y - y0) * w + x - x0) * 4 + c];
  };
  std::vector<float> top(w * 4), bottom(w * 4), left(h * 4), right(h * 4);
  for (unsigned i = 0; i < w; ++i)
    for (unsigned c = 0; c < 4; ++c)
      top[i * 4 + c] = miss(x0 + i, y0, c), bottom[i * 4 + c] = miss(x0 + i, y1 - 1, c);
  for (unsigned i = 0; i < h; ++i)
    for (unsigned c = 0; c < 4; ++c)
      left[i * 4 + c] = miss(x0, y0 + i, c), right[i * 4 + c] = miss(x1 - 1, y0 + i, c);
  const float W = float(w - 1), H = float(h - 1);
  for (unsigned j = 0; j < h; ++j)
    for (unsigned i = 0; i < w; ++i) {
      const float u = i / W, v = j / H;
      for (unsigned c = 0; c < 4; ++c) {
        const float edges = (1 - v) * top[i * 4 + c] + v * bottom[i * 4 + c] +
                            (1 - u) * left[j * 4 + c] + u * right[j * 4 + c];
        const float corners = (1 - u) * (1 - v) * top[c] + u * (1 - v) * top[(w - 1) * 4 + c] +
                              (1 - u) * v * bottom[c] + u * v * bottom[(w - 1) * 4 + c];
        fill[(size_t(j) * w + i) * 4 + c] += edges - corners;
      }
    }
  for (unsigned y = y0; y < y1; ++y)
    for (unsigned x = x0; x < x1; ++x)
      for (unsigned c = 0; c < 4; ++c)
        img.at(x, y)[c] =
            uint8_t(std::clamp(fill[((y - y0) * w + x - x0) * 4 + c] + 0.5f, 0.f, 255.f));
}
void Redraw(Bytes &texture, const Layout &layout, const Slot &slot, const Art &art) {
  auto img = Decode(texture, layout);
  if (slot.clip[2] > img.w || slot.clip[3] > img.h)
    throw std::runtime_error("texture smaller than expected");
  const unsigned rx0 = slot.clip[2] ? slot.clip[0] : 0, ry0 = slot.clip[2] ? slot.clip[1] : 0,
                 rx1 = slot.clip[2] ? slot.clip[2] : img.w,
                 ry1 = slot.clip[2] ? slot.clip[3] : img.h;
  unsigned x0 = rx1, y0 = ry1, x1 = 0, y1 = 0;
  for (unsigned y = ry0; y < ry1; ++y)
    for (unsigned x = rx0; x < rx1; ++x)
      if (img.at(x, y)[3] > 40)
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1),
        y1 = std::max(y1, y + 1);
  if (x1 <= x0)
    throw std::runtime_error("texture holds no logo");
  if (slot.fit == Fit::kBackdrop) {
    x0 = rx0, y0 = ry0, x1 = rx1, y1 = ry1;
    if (x0 > 0 && x1 < img.w)
      FillFromSides(img, x0, y0, x1, y1);
    else // whole picture: the art goes on its own background colour
      for (unsigned y = y0; y < y1; ++y)
        for (unsigned x = x0; x < x1; ++x)
          std::copy_n(img.at(0, 0), 4, img.at(x, y));
  } else if (slot.fit == Fit::kPanel) {
    // Repaint the panel in its dominant colour, then inset by its height so
    // slanted ends stay clear.
    std::vector<unsigned> votes(1 << 15);
    for (unsigned y = y0; y < y1; ++y)
      for (unsigned x = x0; x < x1; ++x)
        if (const auto p = img.at(x, y); p[3] > 200)
          ++votes[(p[0] >> 3) << 10 | (p[1] >> 3) << 5 | p[2] >> 3];
    const unsigned key = unsigned(std::max_element(votes.begin(), votes.end()) - votes.begin());
    const uint8_t colour[3] = {uint8_t((key >> 10) << 3 | 4), uint8_t(((key >> 5) & 31) << 3 | 4),
                               uint8_t((key & 31) << 3 | 4)};
    for (unsigned y = y0; y < y1; ++y)
      for (unsigned x = x0; x < x1; ++x)
        std::copy_n(colour, 3, img.at(x, y));
    const unsigned inset = (y1 - y0) / 6;
    if (x1 - x0 <= 3 * (y1 - y0))
      throw std::runtime_error("panel too narrow");
    x0 += (y1 - y0), x1 -= (y1 - y0), y0 += inset, y1 -= inset;
  } else {
    for (unsigned y = ry0; y < ry1; ++y)
      for (unsigned x = rx0; x < rx1; ++x)
        std::fill_n(img.at(x, y), 4, uint8_t(0));
  }
  unsigned w = x1 - x0, h = y1 - y0;
  if (slot.fit != Fit::kStretch) {
    if (w > h * art.aspect())
      w = std::max(1u, unsigned(h * art.aspect() + 0.5));
    else
      h = std::max(1u, unsigned(w / art.aspect() + 0.5));
  }
  Over(img, art.Draw(w, h, slot.white), x0 + (x1 - x0 - w) / 2, y0 + (y1 - y0 - h) / 2);
  Encode(texture, layout, img, rx0, ry0, rx1, ry1);
}
// The n-th raster of a RenderWare 4 (.rx2) texture library: its arena
// dictionary pairs each raster (0x00020003) with the base resource
// (0x00010031) listed just before it, which holds the texels.
Layout Rx2Raster(const Bytes &rx2, unsigned index) {
  if (rx2.size() < 0x48 || Word(rx2, 0) != 0x89525734)
    throw std::runtime_error("not an RW4 file");
  const uint32_t count = Word(rx2, 0x20), dict = Word(rx2, 0x30), base = Word(rx2, 0x44);
  if (count > 4096)
    throw std::runtime_error("invalid RW4 dictionary");
  unsigned seen = 0;
  for (uint32_t i = 1; i < count; ++i) {
    const size_t e = dict + size_t(i) * 24, prev = e - 24;
    if (Word(rx2, e + 20) != 0x00020003 || Word(rx2, prev + 20) != 0x00010031 ||
        seen++ != index)
      continue;
    const size_t raster = Word(rx2, e), texels = base + size_t(Word(rx2, prev)),
                 size = Word(rx2, prev + 8);
    // D3D texture header: the fetch constant follows ff ff 00 00 ff ff 00 00.
    if (Word(rx2, raster + 0x14) != 0xFFFF0000 || Word(rx2, raster + 0x18) != 0xFFFF0000)
      throw std::runtime_error("unexpected RW4 raster layout");
    if (texels > rx2.size() || size > rx2.size() - texels)
      throw std::runtime_error("RW4 texels out of bounds");
    return FromFetch(rx2, raster + 0x1C, texels);
  }
  throw std::runtime_error("RW4 raster missing");
}
unsigned RedrawMenuLogos(const std::filesystem::path &root,
                         const std::filesystem::path &cache) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(com) && com != RPC_E_CHANGED_MODE)
    throw std::runtime_error("COM unavailable");
  const Art art[] = {Art(10203), Art(10204), Art(10205)};
  unsigned done = 0;
  for (size_t first = 0; first < std::size(kSlots);) {
    const std::string_view name = kSlots[first].archive;
    size_t end = first;
    while (end < std::size(kSlots) && kSlots[end].archive == name)
      ++end;
    try {
      auto original = Read(root / name);
      if (name.ends_with(".rx2")) {
        for (size_t i = first; i < end; ++i)
          Redraw(original, Rx2Raster(original, unsigned(std::stoul(kSlots[i].entry))),
                 kSlots[i], art[kSlots[i].art]);
        Write(cache / name, original);
      } else {
        auto entries = Parse(original);
        for (size_t i = first; i < end; ++i) {
          auto entry = std::find_if(entries.begin(), entries.end(), [&](const Entry &e) {
            return e.name == kSlots[i].entry && !e.marker;
          });
          if (entry == entries.end())
            throw std::runtime_error(std::string("entry ") + kSlots[i].entry + " missing");
          auto texture = Unpack(entry->bytes);
          Redraw(texture, Describe(texture), kSlots[i], art[kSlots[i].art]);
          entry->bytes = std::move(texture);
        }
        Write(cache / name, Repack(original, entries));
      }
      done += unsigned(end - first);
    } catch (const std::exception &e) {
      REXLOG_WARN("[branding] {} kept: {}", name, e.what());
    }
    first = end;
  }
  return done;
}

void Write(const std::filesystem::path &output, const Bytes &bytes) {
  std::filesystem::create_directories(output.parent_path());
  auto temp = output;
  temp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
  std::ofstream file(temp, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  file.close();
  if (!file || !MoveFileExW(temp.c_str(), output.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    throw std::runtime_error("title overlay write failed");
}

} // namespace
void PrepareAssets(const std::filesystem::path &root,
                   const std::filesystem::path &cache) {
  try {
    const std::filesystem::path title =
        "fe/ion/game/screens/bootflow/03_pressstart.big";
    const std::filesystem::path secondary =
        "fe/ion/artassets/pressstart/pressstartlogo.big";
    Write(cache / title,
          Replace(Read(root / title), Resource(10201), "4", 512));
    Write(cache / secondary,
          Replace(Read(root / secondary), Resource(10202), "2", 256));
    REXLOG_INFO("[branding] Rinkside title overlays ready");
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] title overlay unavailable: {}", e.what());
  }
  try {
    const std::filesystem::path helpers =
        "fe/ion/game/pods/helpers/generalhelpers.big";
    Write(cache / helpers, WithoutIntroMovie(Read(root / helpers)));
    REXLOG_INFO("[branding] EA intro movie removed from the bootflow");
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] EA intro movie kept: {}", e.what());
  }
  try {
    REXLOG_INFO("[branding] {} of {} menu EA logos redrawn",
                RedrawMenuLogos(root, cache), std::size(kSlots));
  } catch (const std::exception &e) {
    REXLOG_WARN("[branding] menu EA logos kept: {}", e.what());
  }
}
} // namespace nhl::branding
