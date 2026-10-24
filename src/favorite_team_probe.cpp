// Native bridge and opt-in diagnostics for the favourite-team TV tile. See
// docs/favorite-team-tile.md.
#include "favorite_schedule.h"
#include "generated/default/nhllegacy_init.h"
#include <atomic>
#include <cstdlib>
#include <rex/hook.h>
#include <rex/logging.h>
#include <string>

namespace {
bool Trace() {
  static const bool enabled = [] {
    const char *p = std::getenv("NHL_FAVORITE_TILE_TRACE");
    return p && *p && *p != '0';
  }();
  return enabled;
}
thread_local unsigned provider_depth = 0;
thread_local int provider_favorite = -1;
std::atomic<unsigned> events{0};
bool Record() {
  return Trace() && events.fetch_add(1, std::memory_order_relaxed) < 256;
}
// Strings are supplied by the original setter's caller, which also reads them
// as NUL-terminated guest strings. Bound diagnostics independently of their
// length.
std::string Text(uint8_t *base, uint32_t address, size_t limit) {
  std::string out;
  if (!address)
    return out;
  for (size_t i = 0; i < limit; ++i) {
    const auto c = REX_LOAD_U8(address + uint32_t(i));
    if (!c)
      break;
    out += c >= 32 && c < 127 ? char(c) : '?';
  }
  return out;
}
} // namespace

// ION_GameSetup registration -> sub_832EFDD0 -> provider vtable +0x28.
REX_HOOK_RAW(sub_82ACF1A8) {
  const uint32_t output = ctx.r4.u32;
  provider_favorite = -1;
  if (Record())
    REXLOG_INFO("[favorite-tile] provider enter lr={:08X} output={:08X}",
                uint32_t(ctx.lr), ctx.r4.u32);
  ++provider_depth;
  __imp__sub_82ACF1A8(ctx, base);
  --provider_depth;
  const auto game = nhl::schedule::Current(provider_favorite);
  if (!game || game->home < 0 || game->away < 0)
    return;
  // Side calls stay on the guest thread and use a separate register context.
  // Reserve an aligned frame; the temporary date is above the callee's stack.
  // sub_826EAEE0/8247F328 copy it into a refcounted AptValueString.
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 256;
  const uint32_t text = call.ctx.r1.u32 + 128;
  for (size_t i = 0; i < game->date.size(); ++i)
    REX_STORE_U8(text + uint32_t(i), uint8_t(game->date[i]));
  auto integer = [&](uint32_t key, int value) {
    call.ctx.r3.u32 = output;
    call.ctx.r4.u32 = key;
    call.ctx.r5.s32 = value;
    __imp__sub_826EB0E8(call.ctx, base);
  };
  integer(0x8234BA38, 0); // TYPE: regular season matchup
  integer(0x8203C05C, game->home);
  integer(0x8203CD54, game->away);
  call.ctx.r3.u32 = output;
  call.ctx.r4.u32 = 0x8203C6A8; // DATE
  call.ctx.r5.u32 = text;
  __imp__sub_826EB1D8(call.ctx, base);
  REXLOG_INFO(
      "[favorite-schedule] applied favorite={} home={} away={} date='{}'",
      game->favorite, game->home, game->away, game->date.data());
}
// Native profile's byte-valued setting getter. Slot 28 is proven by the
// provider's caller and by observing Anaheim=0 and Toronto=27 in separate
// menus.
REX_HOOK_RAW(sub_829F9E18) {
  const bool favorite = ctx.r4.u32 == 28;
  __imp__sub_829F9E18(ctx, base);
  if (favorite) {
    nhl::schedule::Request(ctx.r3.s32);
    if (provider_depth)
      provider_favorite = ctx.r3.s32;
  }
  if (favorite && Record())
    REXLOG_INFO("[favorite-tile] profile favourite={}", ctx.r3.s32);
}
// Legacy schedule lookup: r3=favourite ID, r4=44-byte output record.
REX_HOOK_RAW(sub_82BAC198) {
  const uint32_t team = ctx.r3.u32, output = ctx.r4.u32;
  __imp__sub_82BAC198(ctx, base);
  if (provider_depth && Record()) {
    if (ctx.r3.u32 && output)
      REXLOG_INFO("[favorite-tile] legacy team={} record={:08X} "
                  "words={:08X},{},{},{},{},{},{},{},{},{},{}",
                  team, output, REX_LOAD_U32(output), REX_LOAD_U32(output + 4),
                  REX_LOAD_U32(output + 8), REX_LOAD_U32(output + 12),
                  REX_LOAD_U32(output + 16), REX_LOAD_U32(output + 20),
                  REX_LOAD_U32(output + 24), REX_LOAD_U32(output + 28),
                  REX_LOAD_U32(output + 32), REX_LOAD_U32(output + 36),
                  REX_LOAD_U32(output + 40));
    else
      REXLOG_INFO("[favorite-tile] legacy team={} no result", team);
  }
}
REX_HOOK_RAW(sub_826EB0E8) {
  if (provider_depth && Record())
    REXLOG_INFO("[favorite-tile] integer {}={}", Text(base, ctx.r4.u32, 48),
                ctx.r5.s32);
  __imp__sub_826EB0E8(ctx, base);
}
REX_HOOK_RAW(sub_826EB1D8) {
  if (provider_depth && Record())
    REXLOG_INFO("[favorite-tile] string {}='{}' source={:08X}",
                Text(base, ctx.r4.u32, 48), Text(base, ctx.r5.u32, 96),
                ctx.r5.u32);
  __imp__sub_826EB1D8(ctx, base);
}
