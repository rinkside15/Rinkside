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
// - every other free first checks the allocator table (a slot whose vtable passed before and is
//   unchanged is not re-read); the first corrupt entry it finds is logged
//   once with the bytes at and before the object, so a report shows what wrote over it;
// - with a corrupt entry in the table, a non-null pointer is freed by our own walk that
//   skips the corrupt allocators (same owns/free calls as the original); a pointer nobody
//   healthy owns is leaked instead of crashing. Prod 2026-11-10 (D95, single copy): the same
//   null call in this walk from sub_8272BAD0, a non-null free, so the NULL return alone
//   does not cover it.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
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
bool CodeOk(uint32_t fn) { return fn - uint32_t(REX_CODE_BASE) < uint32_t(REX_CODE_SIZE) && (fn & 3) == 0; }

// An allocator the walk can call: object, vtable in .rdata, owns (+32) and free (+28) in code.
bool AllocatorVtableOk(uint8_t* base, uint32_t vt) {
  return VtableOk(vt) && CodeOk(REX_LOAD_U32(vt + 32)) && CodeOk(REX_LOAD_U32(vt + 28));
}
bool AllocatorOk(uint8_t* base, uint32_t obj) { return obj && AllocatorVtableOk(base, REX_LOAD_U32(obj)); }

// Each table slot's vtable that last passed: .rdata does not change, so a free whose slot still
// holds that vtable skips the slot reads (this runs on every free, on every thread).
std::atomic<uint32_t> g_vtable_ok[64];

// r3 of a guest call fn(r3..r5) made on a copy of ctx with its own 192-byte frame (the
// original's free passes r4 = its frame + 96 as scratch).
uint32_t GuestCall(PPCContext& outer, uint8_t* base, uint32_t fn, uint32_t r3, uint32_t r4, uint32_t r5,
                   bool frame_r4) {
  PPCContext c = outer;
  c.r1.u64 = (outer.r1.u32 - 192u) & ~15u;
  c.r3.u64 = r3;
  c.r4.u64 = frame_r4 ? c.r1.u32 + 96u : r4;
  c.r5.u64 = r5;
  {
    PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}

std::atomic<bool> g_leak_reported{false};

std::atomic<bool> g_reported{false};

void Report(uint8_t* base, int index, uint32_t obj, uint32_t vt) {
  if (g_reported.exchange(true)) return;
  std::string bytes;
  // Not before the object's own page: the object is the start of its arena and the page before
  // may not be committed (only the word at obj is known readable).
  const uint32_t from = std::max(obj >= 0x40 ? obj - 0x40 : 0u, obj & ~0xFFFu);
  for (uint32_t a = from; a < obj + 0x40; a += 4) {
    if (a == obj) bytes += "| ";
    bytes += fmt::format("{:08X} ", REX_LOAD_U32(a));
  }
  REXLOG_ERROR("[heap] allocator {} at {:08X} has a corrupt vtable {:08X}; bytes {:08X}..: {}", index, obj, vt, from,
               bytes);
}

}  // namespace

// shared/gameplay/camera_director_lock.cpp: logs when the live camera context is freed, and returns the camera
// director's lock (held across this free) after waiting out a refresh that uses it.
std::unique_lock<std::recursive_timed_mutex> CameraContextFreed(uint8_t* base, uint32_t ptr, uint32_t lr);

extern "C" REX_FUNC(sub_82714390) {
  const uint32_t ptr = ctx.r3.u32;
  if (ptr == 0) return;
  const auto camera_lock = CameraContextFreed(base, ptr, uint32_t(ctx.lr));
  bool corrupt = false;
  const uint32_t g = REX_LOAD_U32(kFramework);
  int32_t count = 0;
  if (g && !REX_LOAD_U8(g + kShutdown)) {
    count = int32_t(REX_LOAD_U32(g + kCount));
    if (count > 64) count = 64;
    for (int32_t i = 0; i < count; ++i) {
      const uint32_t obj = REX_LOAD_U32(g + kList + 4 * uint32_t(i));
      const uint32_t vt = obj ? REX_LOAD_U32(obj) : 0;
      if (vt && vt == g_vtable_ok[i].load(std::memory_order_relaxed)) continue;
      if (!obj || !AllocatorVtableOk(base, vt)) {
        Report(base, i, obj, vt);
        corrupt = true;
        break;
      }
      g_vtable_ok[i].store(vt, std::memory_order_relaxed);
    }
  }
  if (!corrupt) {
    __imp__sub_82714390(ctx, base);
    return;
  }
  // The original would call through the corrupt entry unless an earlier allocator owns ptr.
  for (int32_t i = 0; i < count; ++i) {
    const uint32_t obj = REX_LOAD_U32(g + kList + 4 * uint32_t(i));
    if (!AllocatorOk(base, obj)) continue;
    const uint32_t vt = REX_LOAD_U32(obj);
    if (GuestCall(ctx, base, REX_LOAD_U32(vt + 32), obj, ptr, 0, false) & 0xFF) {
      GuestCall(ctx, base, REX_LOAD_U32(vt + 28), obj, 0, ptr, true);
      return;
    }
  }
  if (!g_leak_reported.exchange(true))
    REXLOG_ERROR("[heap] free({:08X}): no healthy allocator owns it; leaked (lr {:08X})", ptr, uint32_t(ctx.lr));
}
