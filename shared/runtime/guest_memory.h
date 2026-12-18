#pragma once

#include <bit>
#include <cstring>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

namespace nhl::guest {
// Big-endian values in guest buffers and the stack arguments beyond r10.
inline uint32_t LoadBE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::byteswap(v);
}
inline void StoreBE32(uint8_t* p, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 4);
}
inline uint64_t LoadBE64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return std::byteswap(v);
}
inline void StoreBE64(uint8_t* p, uint64_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 8);
}
inline void StoreBE16(uint8_t* p, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 2);
}
inline uint32_t StackArg(PPCContext& ctx, uint8_t* base, int index) {
  // Args past r10 live in the caller's parameter save area (low word of each
  // 8-byte slot), starting with the 9th at r1+0x54.
  return LoadBE32(base + ctx.r1.u32 + 0x54 + (index - 8) * 8);
}

inline uint32_t GuestAlloc(uint32_t size) {
  uint32_t p = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
  if (p) std::memset(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(p), 0, size);
  return p;
}

}  // namespace nhl::guest
