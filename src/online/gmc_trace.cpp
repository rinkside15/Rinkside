// GM Connected (dev): with NHL_GMC_TRACE=1, log what the game's JSON reader makes of each
// league service reply.
//
// sub_8312D960(r3 = reply handler, r4 = text, r5 = length, r6 = field descriptor) reads one
// reply into the handler's records. The descriptor lists containers {name, ?, parent} and
// fields {parent container, key, ...}; a key that is not under the current container stops
// the read (error 10000), so the server's JSON must use the game's own keys exactly.

#include <cstdlib>
#include <string>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_8312D960);

namespace {
bool Tracing() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_GMC_TRACE");
    return v && *v && *v != '0';
  }();
  return on;
}
}  // namespace

extern "C" REX_FUNC(sub_8312D960) {
  if (!Tracing()) {
    __imp__sub_8312D960(ctx, base);
    return;
  }
  const uint32_t text = ctx.r4.u32, length = ctx.r5.u32, descriptor = ctx.r6.u32;
  std::string head;
  for (uint32_t i = 0; i < length && i < 160 && text; ++i) {
    const char c = char(REX_LOAD_U8(text + i));
    head += (c >= 32 && c < 127) ? c : '.';
  }
  __imp__sub_8312D960(ctx, base);
  REXLOG_INFO("[gmc] read {} bytes with descriptor {:08X} (vtable {:08X}) -> {}: {}", length, descriptor,
              descriptor ? REX_LOAD_U32(descriptor) : 0, int32_t(ctx.r3.u32), head);
}
