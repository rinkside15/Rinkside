#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstring>
#include "generated/default/nhllegacy_init.h"

namespace nhl::diagnostics {
// Guarded guest read: a sampled r1 may be garbage or point at uncommitted
// guest pages (host AV on touch). VirtualQuery the host address first.
inline bool SafeGuestLoadU32(uint8_t* base, uint32_t guest_addr,
                             uint32_t* out) {
  uint8_t* host = base + guest_addr + REX_PHYS_HOST_OFFSET(guest_addr);
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(host, &mbi, sizeof(mbi))) return false;
  if (mbi.State != MEM_COMMIT) return false;
  if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
  uint32_t raw;
  std::memcpy(&raw, host, 4);
  *out = _byteswap_ulong(raw);
  return true;
}

}  // namespace nhl::diagnostics
