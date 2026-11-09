// Guard on the engine's free (sub_82714390, reached from 0x828A3478 and every delete).
//
// The free asks each MemoryFramework allocator in turn whether it owns the pointer (vfn +32
// of the 19 allocator objects at G+0x211C8, G = *0x83D945EC, count G+0x23C9C) and hands it
// to the owner's vfn +28. free(NULL) is owned by nobody, so it asks every allocator and
// returns. An allocator object lives at the start of its own arena; when something writes
// over that header the walk calls through a garbage vtable. Prod 2026-11-08 game 2520 (4
// copies) and 2026-11-09 game 2707 (all 8 copies, ~4 min into the first period): every copy
// died at once with "Call to invalid or unregistered function at guest address 0x00000000"
// in this walk, called for free(NULL) from the netcode's message copy (sub_831459B0 ->
// sub_83148680 -> sub_83142DF0). A real pointer stops at its owner, earlier in the list.
//
// - free(NULL) returns at once, as the original does after the walk;
// - every free first checks the allocator table; the first corrupt entry it finds is logged
//   once with the bytes at and before the object, so a report shows what wrote over it.
//   (A corrupt entry is still called for a non-null pointer: there is no safe owner to skip
//   to, and the log line is then the crash report's last.)

#include <atomic>
#include <cstdint>
#include <string>

#include <fmt/format.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"

namespace {

constexpr uint32_t kFramework = 0x83D945EC;  // u32: the MemoryFramework G
constexpr uint32_t kShutdown = 0x23CA0;      // u8: walk skipped when set
constexpr uint32_t kCount = 0x23C9C;         // i32: allocators
constexpr uint32_t kList = 0x211C8;          // u32[count]: allocator objects

bool VtableOk(uint32_t vt) { return vt >= 0x82000000u && vt < 0x82400000u && (vt & 3) == 0; }

std::atomic<bool> g_reported{false};

void Report(uint8_t* base, int index, uint32_t obj, uint32_t vt) {
  if (g_reported.exchange(true)) return;
  std::string bytes;
  const uint32_t from = obj >= 0x40 ? obj - 0x40 : 0;
  for (uint32_t a = from; a < obj + 0x40; a += 4) {
    if (a == obj) bytes += "| ";
    bytes += fmt::format("{:08X} ", REX_LOAD_U32(a));
  }
  REXLOG_ERROR("[heap] allocator {} at {:08X} has a corrupt vtable {:08X}; bytes {:08X}..: {}", index, obj, vt, from,
               bytes);
}

}  // namespace

extern "C" REX_FUNC(sub_82714390) {
  const uint32_t ptr = ctx.r3.u32;
  if (const uint32_t g = REX_LOAD_U32(kFramework); g && !REX_LOAD_U8(g + kShutdown)) {
    const int32_t count = int32_t(REX_LOAD_U32(g + kCount));
    for (int32_t i = 0; i < count && i < 64; ++i) {
      const uint32_t obj = REX_LOAD_U32(g + kList + 4 * uint32_t(i));
      const uint32_t vt = obj ? REX_LOAD_U32(obj) : 0;
      if (!obj || !VtableOk(vt)) {
        Report(base, i, obj, vt);
        break;
      }
    }
  }
  if (ptr == 0) return;
  __imp__sub_82714390(ctx, base);
}
