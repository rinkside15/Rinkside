// A painted card's file (shared/assets/card-art/<id>.jpg, written by tools/content/card_art/pack.py), split into layers.
// The file is one column of 4:1 pictures: the scene; then, when it has a hero, the hero's colours and its mask (white
// where it covers); then, when it has one, the scene in its other light. Shared by the game (nhl_card_pictures.cpp)
// and tools/content/card_previews, so what is previewed is what the game shows.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace nhl::ui::scorer_backgrounds {

struct Layers {
  int w = 0, h = 0;
  std::vector<uint8_t> back, hero, lit;  // RGBA; hero and lit empty when there are none
  uint32_t dark = 0x0A0C14, light = 0x8090A0;
};

// The size to use for a picture drawn `height` pixels high: the smallest of the full size, its half and its quarter
// that isn't smaller. Textures have no mipmaps here, so a much larger one would shimmer.
inline int HalvingsFor(float height, int full) {
  int n = 0;
  while (n < 2 && float(full >> (n + 1)) >= height * 0.92f) ++n;
  return n;
}

// A picture with alpha at half its size `halvings` times over, each colour counting as much as it covers.
inline std::vector<uint8_t> Shrunk(const std::vector<uint8_t>& rgba, int w, int h, int halvings) {
  const int step = 1 << halvings, ow = w / step, oh = h / step;
  std::vector<uint8_t> out(size_t(ow) * oh * 4);
  for (int y = 0; y < oh; ++y)
    for (int x = 0; x < ow; ++x) {
      uint32_t sum[3] = {}, plain[3] = {}, cover = 0;
      for (int j = 0; j < step; ++j)
        for (int i = 0; i < step; ++i) {
          const uint8_t* p = &rgba[(size_t(y * step + j) * w + x * step + i) * 4];
          for (int k = 0; k < 3; ++k) sum[k] += uint32_t(p[k]) * p[3], plain[k] += p[k];
          cover += p[3];
        }
      uint8_t* q = &out[(size_t(y) * ow + x) * 4];
      for (int k = 0; k < 3; ++k) q[k] = uint8_t(cover ? sum[k] / cover : plain[k] / uint32_t(step * step));
      q[3] = uint8_t(cover / uint32_t(step * step));
    }
  return out;
}

// `rgba` is the whole file, w x h, 4 bytes a pixel. Empty (w 0) when its shape isn't a card's.
inline Layers SplitSheet(const uint8_t* rgba, int w, int h, int halvings) {
  Layers out;
  const int tall = w / 4, parts = tall > 0 ? h / tall : 0, step = 1 << halvings;
  if (!rgba || w % 4 || tall < 4 || parts * tall != h || (parts != 1 && parts != 3 && parts != 4) || tall % step || w % step) return out;
  out.w = w / step, out.h = tall / step;
  const auto pixel = [&](int part, int x, int y) { return rgba + (size_t(part * tall + y) * w + x) * 4; };
  const auto layer = [&](int part, int mask) {
    std::vector<uint8_t> px(size_t(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y)
      for (int x = 0; x < out.w; ++x) {
        // Colours are averaged by how much each pixel covers, so an edge never picks up what is behind it.
        uint32_t sum[3] = {}, plain[3] = {}, cover = 0;
        for (int j = 0; j < step; ++j)
          for (int i = 0; i < step; ++i) {
            const uint8_t* p = pixel(part, x * step + i, y * step + j);
            uint32_t a = 255;
            if (mask >= 0) {
              const uint32_t m = pixel(mask, x * step + i, y * step + j)[1];
              a = m < 6 ? 0 : m > 249 ? 255 : m;  // JPEG noise in the mask's flat parts
            }
            for (int k = 0; k < 3; ++k) sum[k] += p[k] * a, plain[k] += p[k];
            cover += a;
          }
        uint8_t* q = &px[(size_t(y) * out.w + x) * 4];
        for (int k = 0; k < 3; ++k) q[k] = uint8_t(cover ? sum[k] / cover : plain[k] / uint32_t(step * step));
        q[3] = uint8_t(cover / uint32_t(step * step));
      }
    return px;
  };
  out.back = layer(0, -1);
  if (parts >= 3) out.hero = layer(1, 2);
  if (parts == 4) out.lit = layer(3, -1);
  uint64_t mean[3] = {};
  for (size_t i = 0; i < out.back.size(); i += 4)
    for (int k = 0; k < 3; ++k) mean[k] += out.back[i + k];
  const uint64_t n = out.back.size() / 4;
  uint32_t m[3], top = 1;
  for (int k = 0; k < 3; ++k) m[k] = uint32_t(mean[k] / n), top = std::max(top, m[k]);
  // The card's dark: the picture's own hue, at a depth white text reads on. Its light: the same hue, bright.
  out.dark = out.light = 0;
  for (int k = 0; k < 3; ++k) {
    out.dark |= std::min(m[k] * 34 / top, 34u) << (16 - 8 * k);
    out.light |= std::min(m[k] * 150 / top + 90, 255u) << (16 - 8 * k);
  }
  return out;
}

}  // namespace nhl::ui::scorer_backgrounds
