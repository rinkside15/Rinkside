#pragma once
#include "shader_converter.h"
#include "texture.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace nhl::direct {
struct Rect { int32_t left, top, right, bottom; };

// Where a draw of the HUD lies in its 1280 by 720 picture (x and y down, before the 2D projection): the box around all its
// vertices, moved by the draw's own transform in c0 to c3. Text (quads) counts too. Movies have
// two floats a vertex, already in clip space. False for large batches.
inline bool HudBox(const CommandReader& state, const DrawCommand& draw, const ConvertedShader& shader, float (&box)[4]) {
  const uint32_t fetch_index = shader.position_fetch, stride = shader.position_stride;
  if (!stride || draw.indexed || !draw.index_count || draw.index_count > 2048) return false;
  const uint32_t* const r = state.registers();
  const uint32_t* const fetch = r + reg::kFetchConstants + fetch_index * 2;
  const int64_t first = int32_t(r[0x2102] << 8) >> 8;
  const int64_t at = int64_t(fetch[0] & kMemoryMask & ~3u) + first * stride * 4;
  if (at < 0 || at + int64_t(draw.index_count) * stride * 4 > int64_t(kMemorySize)) return false;
  const auto c = [&](int row, int column) { return std::bit_cast<float>(r[0x4000 + row * 4 + column]); };
  for (uint32_t i = 0; i < draw.index_count; ++i) {
    float v[3] = {};
    for (uint32_t k = 0; k < shader.position_floats; ++k) {
      uint32_t word;
      std::memcpy(&word, state.memory() + at + int64_t(i) * stride * 4 + k * 4, 4);
      v[k] = std::bit_cast<float>(SwapEndian(word, fetch[1] & 3));
    }
    for (int k = 0; k < 2; ++k) {
      const float p = shader.position_floats == 2 ? (k ? (1 - v[1]) * 360 : (v[0] + 1) * 640) : v[0] * c(0, k) + v[1] * c(1, k) + v[2] * c(2, k) + c(3, k);
      if (!(std::abs(p) < 1e6f)) return false;
      box[k] = i ? std::min(box[k], p) : p;
      box[k + 2] = i ? std::max(box[k + 2], p) : p;
    }
  }
  return true;
}

inline int32_t Signed15(uint32_t value) { return int32_t(value << 17) >> 17; }

inline Rect WindowOffset(const CommandReader& state) {
  const uint32_t v = state.Register(0x2080);
  return {Signed15(v), Signed15(v >> 16), 0, 0};
}

inline Rect Scissor(const CommandReader& state) {
  const uint32_t tl = state.Register(0x2081), br = state.Register(0x2082);
  Rect r{int32_t(tl & 0x3FFF), int32_t(tl >> 16 & 0x3FFF), int32_t(br & 0x3FFF), int32_t(br >> 16 & 0x3FFF)};
  if (!(tl >> 31)) {
    const Rect offset = WindowOffset(state);
    r.left += offset.left, r.right += offset.left;
    r.top += offset.top, r.bottom += offset.top;
  }
  const uint32_t screen_tl = state.Register(0x200E), screen_br = state.Register(0x200F);
  r.left = std::max({r.left, Signed15(screen_tl), 0});
  r.top = std::max({r.top, Signed15(screen_tl >> 16), 0});
  r.right = std::max(std::min({r.right, Signed15(screen_br), int32_t(state.Register(0x2000) & 0x3FFF)}), r.left);
  r.bottom = std::max(std::min(r.bottom, Signed15(screen_br >> 16)), r.top);
  return r;
}

// Vertices of a rectangle draw or a copy, in target pixels.
inline Rect RectangleFrom(const CommandReader& state, uint32_t stride, float* rest) {
  const uint32_t* fetch = state.registers() + reg::kFetchConstants;
  const uint32_t at = fetch[0] & kMemoryMask & ~3u;
  float v[3][7] = {};
  if (at + 3 * stride * 4 <= kMemorySize)
    for (uint32_t i = 0; i < 3; ++i)
      for (uint32_t k = 0; k < stride; ++k) {
        uint32_t word;
        std::memcpy(&word, state.memory() + at + (i * stride + k) * 4, 4);
        v[i][k] = std::bit_cast<float>(SwapEndian(word, fetch[1] & 3));
      }
  const float half = state.Register(0x2302) & 1 ? 0.0f : 0.5f;
  auto edge = [&](float value) { return int32_t(std::ceil(value + half - 0.5f)); };
  Rect r{edge(std::min({v[0][0], v[1][0], v[2][0]})), edge(std::min({v[0][1], v[1][1], v[2][1]})),
         edge(std::max({v[0][0], v[1][0], v[2][0]})), edge(std::max({v[0][1], v[1][1], v[2][1]}))};
  if (rest)
    for (uint32_t k = 2; k < stride; ++k) rest[k - 2] = v[0][k];
  if (state.Register(0x2205) >> 16 & 1) {
    const Rect offset = WindowOffset(state);
    r.left += offset.left, r.right += offset.left;
    r.top += offset.top, r.bottom += offset.top;
  }
  const Rect scissor = Scissor(state);
  r.left = std::clamp(r.left, scissor.left, scissor.right);
  r.right = std::clamp(r.right, scissor.left, scissor.right);
  r.top = std::clamp(r.top, scissor.top, scissor.bottom);
  r.bottom = std::clamp(r.bottom, scissor.top, scissor.bottom);
  return r;
}

inline uint32_t SamplesX(uint32_t samples) { return samples == 4 ? 2 : 1; }
inline uint32_t SamplesY(uint32_t samples) { return samples >= 2 ? 2 : 1; }

// Bytes a texture's levels can occupy, for noticing changes.
inline void TextureRange(const TextureDescription& t, uint32_t first, uint32_t last, uint32_t& address, uint32_t& size) {
  TextureLevel a, b;
  address = size = 0;
  if (!GetTextureLevel(t, first, a) || !GetTextureLevel(t, last, b)) return;
  address = a.address;
  size = uint32_t(std::min<uint64_t>(uint64_t(b.address) + uint64_t(b.layer_bytes) * t.layers, kMemorySize) - a.address);
}

}  // namespace nhl::direct
