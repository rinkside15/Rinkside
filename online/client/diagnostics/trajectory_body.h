// The trajectory "body" every world object keeps at object+0x20: a CSkelTrajectory (0xD0
// bytes) for the 40 players and the referee, a CPuckTrajectory (0xE0) for the puck. Both
// derive from the base built by sub_8358C4E8 (reset sub_8358C5C8, SetVelocity sub_8358CAC8):
//   +0x00 vtable                     +0x10 serializer handle (sub_83580290 / sub_835802D8)
//   +0x20 orientation quaternion     +0x30 position x, y, z (+w)   +0x40 previous position
//   +0x50 velocity x, y, z (+w)      +0x60, +0x70 vectors          +0x80/+0x84 heading (prev/cur)
//   +0x88 velocity heading           +0x90 horizontal speed        +0x94 object index
//   CSkelTrajectory (ctor sub_83598950): +0xC0 the owning object (a heap pointer).
// No heap pointer lies in +0x20..+0x93: the constructor and reset store only float vector
// constants and floats there, and SetVelocity stores the caller's vector at +0x50 and
// derived floats at +0x88/+0x90. The pointers are +0x00, +0x10 and +0xC0.
#pragma once

#include <cstdint>
#include <cstring>

namespace nhl::trajectory {

constexpr uint32_t kSkelVtable = 0x822974A0;  // CSkelTrajectory
constexpr uint32_t kPuckVtable = 0x8229746C;  // CPuckTrajectory
constexpr uint32_t kPosition = 0x30, kVelocity = 0x50, kVectorBytes = 12;

// The body's allocation size from its vtable (big-endian word at +0); 0 for any other type.
inline uint32_t BodySize(uint32_t vtable) {
  return vtable == kSkelVtable ? 0xD0 : vtable == kPuckVtable ? 0xE0 : 0;
}

// Copies a body into a `slot`-byte record: its own bytes, zeros after (never the heap beyond
// it). `body` points at the guest bytes (big-endian).
inline void CopyBody(const uint8_t* body, uint8_t* out, uint32_t slot) {
  const uint32_t vtable = uint32_t(body[0]) << 24 | uint32_t(body[1]) << 16 | uint32_t(body[2]) << 8 | body[3];
  uint32_t n = BodySize(vtable);
  if (n > slot) n = slot;
  std::memcpy(out, body, n);
  std::memset(out + n, 0, slot - n);
}

}  // namespace nhl::trajectory
