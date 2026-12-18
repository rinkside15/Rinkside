// Guard on the front end's script value stack (the recursive interpreter sub_82483F48 /
// sub_82489A18 / sub_8248CC38 / sub_82485268).
//
// sub_8249F0C0(stack, n, value) replaces the top n values with `value`: value->vfn0 (add a
// reference), then for each popped object obj->vfn4 (drop a reference). sub_8249F160(stack)
// pops one (vfn4). Stack: +0 count, +8 the u32 slots.
//
// Prod 2026-11-11 (0.24.1): OGChroma 10:38 UTC and STLPrimetime21 00:29 UTC both died with
// "Call to invalid or unregistered function at guest address 0xFE025E7C / 0xFE014200" from
// sub_8249F0C0 (+0x152 = the drop-reference call), same 30-frame stack, both in GM Connected
// menus minutes after a burst of roster reads: a popped value whose memory had been freed and
// reused, so its "vtable" pointed at data. The console would have jumped to garbage as well.
//
// Here a call is made only when the object is non-null, its vtable is in the executable's
// read-only data and the slot points at code. A bad one is skipped (a reference never added
// or dropped on memory that is no longer the object) and logged once with the caller and the
// object's bytes, so the next report says what the slot held.

#include <atomic>
#include <cstdint>
#include <string>

#include <fmt/format.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"

namespace {

bool VtableOk(uint32_t vt) { return vt >= 0x82000000u && vt < 0x82400000u && (vt & 3) == 0; }
bool CodeOk(uint32_t fn) { return fn - uint32_t(REX_CODE_BASE) < uint32_t(REX_CODE_SIZE) && (fn & 3) == 0; }
bool GuestOk(uint32_t a) { return a >= 0x40000000u && a < 0xFFFF0000u && (a & 3) == 0; }

std::atomic<int> g_reports{0};

void Report(uint8_t* base, const char* what, uint32_t obj, uint32_t lr) {
  if (g_reports.fetch_add(1) >= 4) return;
  std::string bytes;
  if (GuestOk(obj))
    for (uint32_t a = obj; a < obj + 0x20; a += 4) bytes += fmt::format("{:08X} ", REX_LOAD_U32(a));
  REXLOG_ERROR("[script-guard] {}: object {:08X} has no valid vtable (bytes: {}); call skipped (lr {:08X})", what,
               obj, bytes.empty() ? "unreadable" : bytes, lr);
}

// obj->vtable[slot](obj) if the object looks alive; false when skipped.
bool CallSlot(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t slot, const char* what) {
  const uint32_t lr = uint32_t(ctx.lr);
  if (!GuestOk(obj)) {
    Report(base, what, obj, lr);
    return false;
  }
  const uint32_t vt = REX_LOAD_U32(obj);
  if (!VtableOk(vt) || !CodeOk(REX_LOAD_U32(vt + slot))) {
    Report(base, what, obj, lr);
    return false;
  }
  const uint32_t fn = REX_LOAD_U32(vt + slot);
  ctx.r3.u64 = obj;
  REX_CALL_INDIRECT_FUNC(fn);
  return true;
}

}  // namespace

// Same steps as the original (savegprlr_28 frame of 128 bytes, r28-r31 kept by our C++ locals
// instead, so they are restored by hand).
extern "C" REX_FUNC(sub_8249F0C0) {
  const uint32_t stack = ctx.r3.u32;
  const int32_t n = ctx.r4.s32;
  const uint32_t value = ctx.r5.u32;
  const uint64_t r1 = ctx.r1.u64, lr = ctx.lr;
  const uint64_t r28 = ctx.r28.u64, r29 = ctx.r29.u64, r30 = ctx.r30.u64, r31 = ctx.r31.u64;
  ctx.r1.u64 = r1 - 128 - 32;  // room the original reserved, so callees see a normal frame
  if (int32_t(REX_LOAD_U32(stack)) >= n) {
    ctx.lr = 0x8249F0F8;
    CallSlot(ctx, base, value, 0, "push");
    for (int32_t i = 1; i <= n; ++i) {
      const uint32_t count = REX_LOAD_U32(stack);
      const uint32_t slots = REX_LOAD_U32(stack + 8);
      const uint32_t obj = REX_LOAD_U32(slots + 4 * (count - uint32_t(i)));
      ctx.lr = 0x8249F128;
      CallSlot(ctx, base, obj, 4, "pop");
    }
    const uint32_t count = REX_LOAD_U32(stack);
    const uint32_t slots = REX_LOAD_U32(stack + 8);
    REX_STORE_U32(slots + 4 * (count - uint32_t(n)), value);
    REX_STORE_U32(stack, count - uint32_t(n) + 1);
  }
  ctx.r1.u64 = r1;
  ctx.lr = lr;
  ctx.r28.u64 = r28, ctx.r29.u64 = r29, ctx.r30.u64 = r30, ctx.r31.u64 = r31;
}

extern "C" REX_FUNC(sub_8249F160) {
  const uint32_t stack = ctx.r3.u32;
  const uint64_t r1 = ctx.r1.u64, lr = ctx.lr, r31 = ctx.r31.u64;
  ctx.r1.u64 = r1 - 96;
  const uint32_t count = REX_LOAD_U32(stack);
  const uint32_t slots = REX_LOAD_U32(stack + 8);
  ctx.lr = 0x8249F198;
  CallSlot(ctx, base, REX_LOAD_U32(slots + 4 * count - 4), 4, "pop one");
  REX_STORE_U32(stack, REX_LOAD_U32(stack) - 1);
  ctx.r1.u64 = r1;
  ctx.lr = lr;
  ctx.r31.u64 = r31;
}

// Two more pops of the same stack, from other callers (copies of the code above in another unit):
// sub_82464908(stack) pops one when the stack is not empty; sub_82464968(stack, n) pops n when
// 0 < n <= count. Prod 0.32.11-0.33.2 (rydog51 x2, Slavis, calguy98): "[script-guard] push: object
// FE0xxxxx has no valid vtable ... call skipped", then a moment later "Call to invalid or unregistered
// function at guest address 0x00000020" at sub_82464908's drop-reference call (guest lr 82464948):
// the value the guarded push skipped was still on the stack and this unguarded pop called its
// "vtable" slot 4. Same checks here; a bad value is still popped (the count goes down as before).

// Original: 96-byte frame, r31 saved.
extern "C" REX_FUNC(sub_82464908) {
  const uint32_t stack = ctx.r3.u32;
  const uint64_t r1 = ctx.r1.u64, lr = ctx.lr, r31 = ctx.r31.u64;
  ctx.r1.u64 = r1 - 96;
  const uint32_t count = REX_LOAD_U32(stack);
  if (int32_t(count) > 0) {
    const uint32_t slots = REX_LOAD_U32(stack + 8);
    ctx.lr = 0x82464948;
    CallSlot(ctx, base, REX_LOAD_U32(slots + 4 * count - 4), 4, "pop one (82464908)");
    REX_STORE_U32(stack, REX_LOAD_U32(stack) - 1);
  }
  ctx.r1.u64 = r1;
  ctx.lr = lr;
  ctx.r31.u64 = r31;
}

// Original: savegprlr_29, 112-byte frame (r29-r31 and lr restored by hand here).
extern "C" REX_FUNC(sub_82464968) {
  const uint32_t stack = ctx.r3.u32;
  const int32_t n = ctx.r4.s32;
  const uint64_t r1 = ctx.r1.u64, lr = ctx.lr;
  const uint64_t r29 = ctx.r29.u64, r30 = ctx.r30.u64, r31 = ctx.r31.u64;
  ctx.r1.u64 = r1 - 112 - 24;  // the frame the original reserved below its register save area
  if (n > 0 && int32_t(REX_LOAD_U32(stack)) >= n) {
    for (int32_t i = 1; i <= n; ++i) {
      const uint32_t count = REX_LOAD_U32(stack);
      const uint32_t slots = REX_LOAD_U32(stack + 8);
      ctx.lr = 0x824649C8;
      CallSlot(ctx, base, REX_LOAD_U32(slots + 4 * (count - uint32_t(i))), 4, "pop n (82464968)");
    }
    REX_STORE_U32(stack, REX_LOAD_U32(stack) - uint32_t(n));
  }
  ctx.r1.u64 = r1;
  ctx.lr = lr;
  ctx.r29.u64 = r29, ctx.r30.u64 = r30, ctx.r31.u64 = r31;
}
