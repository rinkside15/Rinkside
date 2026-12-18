#pragma once

#include <rex/hook.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"

namespace nhl::guest {
// r3 = vcall(object, offset, r4..r8).
inline uint32_t VCall(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t offset, uint64_t r4 = 0,
               uint64_t r5 = 0, uint64_t r6 = 0, uint64_t r7 = 0, uint64_t r8 = 0) {
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(object) + offset);
  PPCContext c = ctx;
  c.r3.u64 = object;
  c.r4.u64 = r4;
  c.r5.u64 = r5;
  c.r6.u64 = r6;
  c.r7.u64 = r7;
  c.r8.u64 = r8;
  {
    PPCContext &ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}
}  // namespace nhl::guest
