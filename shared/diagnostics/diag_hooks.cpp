// Crash context, guest stack sampling, frame traces and palette dumps.
#include "generated/default/nhllegacy_init.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <rex/graphics/graphics_system.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include "shared/diagnostics/guest_read.h"

using nhl::diagnostics::SafeGuestLoadU32;

// Captured once from any guest function's `base` (the host base of guest
// address space). Used by the guarded-read helpers below.
static std::atomic<uint8_t*> g_guest_base{nullptr};

// --- Crash-context tap (always on, zero cost until a crash) ------------------
// REX_FATAL (e.g. "Call to invalid or unregistered function") ends in abort();
// UCRT raises SIGABRT before fail-fast, so this handler snapshots the dying
// thread's guest context to nullcall_ctx.txt. lr = guest return address of the
// offending bctrl/branch; last_indirect_target = the unregistered callee.
// (lldb can't usefully attach to the 124MB exe, so this is the crash tool.)
static void AbortContextTap(int) {
  auto* ts = rex::runtime::ThreadState::Get();
  if (ts && ts->context()) {
    const PPCContext* c = ts->context();
    FILE* f = std::fopen("nullcall_ctx.txt", "w");
    if (f) {
      std::fprintf(f,
                   "lr=%08llX last_indirect_target=%08X r3=%08X r4=%08X "
                   "r29=%08X r30=%08X r31=%08X\n",
                   static_cast<unsigned long long>(c->lr),
                   c->last_indirect_target, c->r3.u32, c->r4.u32, c->r29.u32,
                   c->r30.u32, c->r31.u32);
      std::fclose(f);
    }
  }
  _exit(3);
}

static const int g_abort_tap_installed = [] {
  std::signal(SIGABRT, AbortContextTap);
  return 0;
}();

// Capture g_guest_base from the generic thread-create wrapper (runs early,
// pure passthrough — no behavioral change).
REX_EXTERN(__imp__sub_8306B6A0);
extern "C" REX_FUNC(sub_8306B6A0) {
  g_guest_base.store(base);
  __imp__sub_8306B6A0(ctx, base);
}

// --- Debugging tool 1: in-process guest call-stack sampler (gated off) -------
// Enumerate XThreads via the kernel object table and walk each thread's PPC
// back-chain (old r1 at 0(r1), caller LR saved at -8(old r1) by __savegprlr).
// Two snapshots 10s apart distinguish "blocked" (identical lr) from "running".
// Annotate the output with tools/re/annotate_guest_stacks.py.
static constexpr bool g_stacks_on = false;

[[maybe_unused]] static void DumpGuestStacksOnce(FILE* f) {
  auto* ks = rex::runtime::current_kernel_state();
  uint8_t* base = g_guest_base.load();
  if (!ks || !base) {
    std::fprintf(f, "(kernel state or guest base unavailable)\n");
    return;
  }
  auto threads = ks->object_table()->GetObjectsByType<rex::system::XThread>();
  std::fprintf(f, "=== %zu guest threads ===\n", threads.size());
  for (auto& t : threads) {
    auto* ts = t->thread_state();
    const PPCContext* c = ts ? ts->context() : nullptr;
    if (!c) continue;
    std::fprintf(f, "tid=%04X name='%s' lr=%08X r1=%08X\n  stack:",
                 t->thread_id(), t->name().c_str(),
                 static_cast<uint32_t>(c->lr), c->r1.u32);
    uint32_t sp = c->r1.u32;
    std::fprintf(f, " %08X", static_cast<uint32_t>(c->lr));
    for (int i = 0; i < 24 && sp >= 0x10000 && sp < 0xC0000000; ++i) {
      uint32_t old_sp = 0, saved_lr = 0;
      if (!SafeGuestLoadU32(base, sp, &old_sp)) break;
      if (old_sp <= sp || old_sp - sp > 0x400000) break;
      if (!SafeGuestLoadU32(base, old_sp - 8, &saved_lr)) break;
      std::fprintf(f, " <-%08X", saved_lr);
      sp = old_sp;
    }
    std::fprintf(f, "\n");
  }
  std::fflush(f);
}

static const int g_stack_sampler_started = [] {
  if (!g_stacks_on) return 0;
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(30));
    FILE* f = std::fopen("guest_stacks.txt", "w");
    if (!f) return;
    std::fprintf(f, "--- snapshot A (t=30s) ---\n");
    DumpGuestStacksOnce(f);
    std::this_thread::sleep_for(std::chrono::seconds(10));
    std::fprintf(f, "--- snapshot B (t=40s) ---\n");
    DumpGuestStacksOnce(f);
    std::fclose(f);
  }).detach();
  return 0;
}();

// --- Debugging tool 2: single-frame GPU trace dumper (gated off) -------------
// Continuous trace_gpu_stream corrupts past a 2GB total (boot+menus fill it
// before reaching in-game). RequestFrameTrace() dumps ONE frame to a tiny .xtr
// instead. To capture in-game frames: set g_ft_on=true + rebuild — the timer
// dumps one frame every 3s for ~4 min starting 45s in, so holding on a target
// view (e.g. black equipment) catches it. Needs trace_gpu_prefix in
// nhllegacy_app.h. Each dump = ~1-37MB and parses standalone; no 2GB issue.
static constexpr bool g_ft_on = false;
static const int g_frame_trace_timer = [] {
  if (!g_ft_on) return 0;
  std::thread([] {
    // VP6 boot movie plays in the first ~15s — capture early + frequently.
    std::this_thread::sleep_for(std::chrono::seconds(2));
    auto* rt = rex::Runtime::instance();
    if (!rt) return;
    auto* gs =
        static_cast<rex::graphics::GraphicsSystem*>(rt->graphics_system());
    if (!gs) return;
    for (int i = 0; i < 40; ++i) {
      gs->RequestFrameTrace();
      std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    }
  }).detach();
  return 0;
}();

// --- Diagnostic tool 3: team-color palette dump (Phase A, gated on) ----------
// The tint-black equipment is fed by a packed team-color palette in guest
// memory near 0x1d2d0000 (4-byte RGBA entries): most white (no-tint), ~9 come
// out BLACK (0,0,0,{0,1,4}) = the broken team colors. This scans the region in
// a full game to (a) confirm the address is stable this run and (b) capture the
// exact addresses of the black entries, so the Phase-B write-watch can be
// narrowed to those pages. Dumps every "interesting" word (not pure-0, not
// 0xFFFFFFFF) with its address -> palette_dump.txt at three in-game samples.
static constexpr bool g_palette_dump = false;

[[maybe_unused]] static void DumpPaletteRegion(FILE* f, uint32_t lo,
                                               uint32_t hi) {
  auto* ks = rex::runtime::current_kernel_state();
  if (!ks || !ks->memory()) {
    std::fprintf(f, "  (no memory)\n");
    return;
  }
  auto* mem = ks->memory();
  int white = 0, zero = 0, black = 0, color = 0, listed = 0, committed_pages = 0;
  for (uint32_t pa = lo; pa < hi; pa += 0x1000) {
    uint8_t* phost = mem->TranslatePhysical<uint8_t*>(pa);
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(phost, &mbi, sizeof(mbi))) continue;
    if (mbi.State != MEM_COMMIT) continue;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) continue;
    committed_pages++;
    for (uint32_t off = 0; off < 0x1000; off += 4) {
      uint32_t raw;
      std::memcpy(&raw, phost + off, 4);
      uint32_t v = _byteswap_ulong(raw);
      if (v == 0xFFFFFFFF) { white++; continue; }
      if (v == 0) { zero++; continue; }
      bool blk = ((v & 0x00FFFFFFu) == 0) || ((v & 0xFFFFFF00u) == 0);
      if (blk) black++; else color++;
      if (listed < 500) {
        std::fprintf(f, "  @%08X = %08X %s\n", pa + off, v,
                     blk ? "BLACK" : "color");
        listed++;
      }
    }
  }
  std::fprintf(f,
               "  [%08X..%08X committed_pages=%d white=%d zero=%d black=%d "
               "color=%d]\n",
               lo, hi, committed_pages, white, zero, black, color);
  std::fflush(f);
}

static const int g_palette_dump_timer = [] {
  if (!g_palette_dump) return 0;
  std::thread([] {
    const int when[] = {90, 130, 170};
    for (int idx = 0; idx < 3; ++idx) {
      std::this_thread::sleep_for(std::chrono::seconds(
          idx == 0 ? when[0] : when[idx] - when[idx - 1]));
      FILE* f = std::fopen("palette_dump.txt", "a");
      if (!f) continue;
      std::fprintf(f, "=== sample %d (t=%ds) ===\n", idx, when[idx]);
      // Scan a wide physical window around the prior-session palette base.
      DumpPaletteRegion(f, 0x1d000000u, 0x1d400000u);
      std::fclose(f);
    }
  }).detach();
  return 0;
}();
