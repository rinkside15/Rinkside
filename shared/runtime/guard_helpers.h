#pragma once

#include <cstdlib>

#include <rex/hook.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace nhl::guards {
inline bool Env(const char* name, char want) {
  const char* v = std::getenv(name);
  return v && *v == want;
}

inline uint32_t CallVirtual(PPCContext& c, uint8_t* base, uint32_t slot) {
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(c.r3.u32) + slot);
  PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
  REX_CALL_INDIRECT_FUNC(fn);
  return c.r3.u32;
}
}  // namespace nhl::guards
