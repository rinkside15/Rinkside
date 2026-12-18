#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

#include "offline/pwhl/save_convert.h"
#include "offline/rosters/save_migration.h"
#include "shared/runtime/guest_memory.h"
#include "shared/rosters/guest_roster.h"

using nhl::guest::GuestAlloc;

// Saves made before the PWHL expansion (offline/pwhl/save_convert.h): roster, Season, Be a GM and Be a Pro saves on an
// older database layout, rebuilt on the new one with the game's inflate and deflate. After UpgradeOldRosterSaves, so a
// roster from before the 32-team roster gets that upgrade (and its 32-team content) first.
REX_EXTERN(sub_82BB6EE0);  // (source, size, out, out size) -> bytes inflated (Load Roster's)
REX_EXTERN(sub_82BB6E18);  // (source, size, out, out size) -> bytes deflated (the roster save's)
namespace nhl::saves {
void ConvertSavesForPwhl(PPCContext& ctx, uint8_t* base) {
  constexpr uint32_t kBuffer = 24u << 20;  // the converter's limit is 20 MB
  const uint32_t in = GuestAlloc(kBuffer), out = GuestAlloc(kBuffer);
  struct Free {
    uint32_t block;
    ~Free() {
      if (block) REX_KERNEL_MEMORY()->SystemHeapFree(block);
    }
  } free_in{in}, free_out{out};
  if (!in || !out) return;
  auto guest = [&](auto fn, uint32_t size, uint32_t cap) {
    rex::CallFrame call(ctx);
    nhl::rosters::SideFrame(call);
    call.ctx.r3.u64 = in;
    call.ctx.r4.u64 = size;
    call.ctx.r5.u64 = out;
    call.ctx.r6.u64 = cap;
    fn(call.ctx, base);
    return call.ctx.r3.u32;
  };
  const nhl::pwhl::Inflate inflate = [&](const std::vector<uint8_t>& stream, uint32_t capacity) {
    if (stream.size() > kBuffer || capacity > kBuffer) return std::vector<uint8_t>();
    std::memcpy(base + in, stream.data(), stream.size());
    const uint32_t n = guest(sub_82BB6EE0, uint32_t(stream.size()), capacity);
    return n && n <= capacity ? std::vector<uint8_t>(base + out, base + out + n) : std::vector<uint8_t>();
  };
  const nhl::pwhl::Deflate deflate = [&](const uint8_t* data, uint32_t size, uint32_t capacity) {
    if (size > kBuffer || capacity > kBuffer) return std::vector<uint8_t>();
    std::memcpy(base + in, data, size);
    const uint32_t n = guest(sub_82BB6E18, size, capacity);
    return n && n <= capacity ? std::vector<uint8_t>(base + out, base + out + n) : std::vector<uint8_t>();
  };
  if (const int n = nhl::pwhl::ConvertSaves(inflate, deflate))
    REXLOG_INFO("[pwhl] {} save(s) converted to the PWHL layout", n);
}
}  // namespace nhl::saves
