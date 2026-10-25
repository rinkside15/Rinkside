// In-game player indicator labels in the gamertag's rank / role color.
//
// sub_8365FC48 draws each indicator label (an online gamertag, or a player
// name offline) through sub_836589C8, passing the label texture (white glyph
// coverage) and an RGBA tint in r9 whose RGB it sets to 1.0. Only that call
// (return address 0x8365FDC8) is restyled: the tint's RGB is replaced, its
// alpha (the indicator's fade) is kept. At that call:
//   r3  = indicator renderer          r30 -> draw entry; u32[r30] = indicator id
//   r28 = flattened skater index      r9  -> RGBA tint (4 big-endian floats)
// The label is a gamertag when u32[r3 + 2444 + 24*id] == 2 and id < 14; its
// text is cached by the name-texture owner (u32[u32[r3 + 144] + 116]) at
// owner + 6320 + 17*(bank*6 + slot), slot = u32[owner + 6264 + 4*id], bank =
// r28 >= 20 (the same lookup sub_836141B8 uses to pick its texture).

#include "generated/default/nhllegacy_init.h"
#include "name_tags.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <rex/logging.h>
#include <set>
#include <string>

namespace {
constexpr uint32_t kLabelDraw = 0x8365FDC8;

std::string Gamertag(PPCContext &ctx, uint8_t *base) {
  const uint32_t self = ctx.r3.u32, id = REX_LOAD_U32(ctx.r30.u32);
  if (id >= 14 || REX_LOAD_U32(self + 2444 + 24 * id) != 2) return {};
  const uint32_t owner = REX_LOAD_U32(REX_LOAD_U32(self + 144) + 116);
  if (!owner) return {};
  const uint32_t slot = REX_LOAD_U32(owner + 6264 + 4 * id), bank = ctx.r28.s32 >= 20;
  if (slot >= 6) return {};
  std::string tag;
  for (uint32_t at = owner + 6320 + 17 * (bank * 6 + slot), i = 0; i < 16; ++i) {
    const char c = char(REX_LOAD_U8(at + i));
    if (!c) break;
    if (c < 0x20 || c > 0x7E) return {};
    tag += c;
  }
  return tag;
}

// NHL_NAME_TAG_SHOTS=1 with NHL_DEV_PAD: screenshot the first few frames that draw
// a styled gamertag label (the dev pad takes "shot" commands from its file).
void ShotForTesting(const std::string &tag) {
  static const bool on = std::getenv("NHL_NAME_TAG_SHOTS") && std::getenv("NHL_DEV_PAD");
  static int taken = 0;
  static auto last = std::chrono::steady_clock::time_point{};
  if (!on || taken >= 6 || std::chrono::steady_clock::now() - last < std::chrono::milliseconds(300))
    return;
  last = std::chrono::steady_clock::now();
  if (FILE *pad = std::fopen(std::getenv("NHL_DEV_PAD"), "a")) {
    std::fprintf(pad, "shot nametag_%d_%s\n", taken++, tag.c_str());
    std::fclose(pad);
  }
}

void Restyle(PPCContext &ctx, uint8_t *base) {
  auto style = nhl::name_tags::TestStyle();
  if (!style) {
    const auto tag = Gamertag(ctx, base);
    if (tag.empty()) return;
    static std::mutex mutex;
    static std::set<std::string> seen;
    if (std::lock_guard lock(mutex); seen.insert(tag).second)
      REXLOG_INFO("[name-tags] indicator label for gamertag {}", tag);
    style = nhl::name_tags::ForGamertag(tag);
    if (!style) return;
    ShotForTesting(tag);
  }
  for (int channel = 0; channel < 3; ++channel) {
    const float value = float((style->color >> (16 - 8 * channel)) & 0xFF) / 255.0f;
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    REX_STORE_U32(ctx.r9.u32 + 4 * channel, bits);
  }
}
}  // namespace

REX_EXTERN(__imp__sub_836589C8);
extern "C" REX_FUNC(sub_836589C8) {
  if (ctx.lr == kLabelDraw) Restyle(ctx, base);
  __imp__sub_836589C8(ctx, base);
}
