// Guest thread pacing probe (NHL_THREAD_PROBE=1): which guest threads wait,
// sleep, yield and arm timers, from where, and with what timeouts. Used to find
// the gameplay simulation thread and how it paces itself, which lockstep
// netplay has to lock to the frame (online/client/netplay/netplay.cpp).
//
// Every hook is a pass-through to the SDK entry. With the env var set, stats are
// keyed by (guest thread start address, return address, call) and written to
// thread_probe.txt in the working directory every 300 presented frames (the
// counter is bumped from the netplay VdSwap hook via ThreadProbeOnFrame()).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <tuple>

#include "generated/default/nhllegacy_init.h"
#include "shared/diagnostics/menu_probe.h"

#include <rex/hook.h>
#include <rex/system/xthread.h>
#include <rex/types.h>

namespace rex::kernel::xboxkrnl {
u32 KeDelayExecutionThread_entry(u32 processor_mode, u32 alertable, mapped_u64 interval_ptr);
u32 KeWaitForSingleObject_entry(mapped_void object_ptr, u32 wait_reason, u32 processor_mode,
                                u32 alertable, mapped_u64 timeout_ptr);
u32 NtWaitForSingleObjectEx_entry(u32 object_handle, u32 wait_mode, u32 alertable,
                                  mapped_u64 timeout_ptr);
u32 KeWaitForMultipleObjects_entry(u32 count, mapped_u32 objects_ptr, u32 wait_type,
                                   u32 wait_reason, u32 processor_mode, u32 alertable,
                                   mapped_u64 timeout_ptr, mapped_void wait_block_array_ptr);
u32 NtYieldExecution_entry();
u32 NtSetTimerEx_entry(u32 timer_handle, mapped_u64 due_time_ptr, mapped_void routine_ptr,
                       u32 unk_one, mapped_void routine_arg, u32 resume, u32 period_ms,
                       u32 unk_zero);
}  // namespace rex::kernel::xboxkrnl

namespace {

namespace kx = rex::kernel::xboxkrnl;

const bool g_enabled = [] {
  const char* v = std::getenv("NHL_THREAD_PROBE");
  return v && *v && *v != '0';
}();

struct Stat {
  uint64_t calls = 0;
  int64_t min_timeout = INT64_MAX;  // 100ns units, relative (negative raw = relative)
  int64_t max_timeout = INT64_MIN;
  uint64_t no_timeout = 0;          // infinite waits
  std::string extra;                // e.g. timer period
  std::string stack;                // guest call chain at the first call
};

// Bounds-checked guest load (stack walks can hit unmapped pages).
bool SafeLoadU32(uint8_t* base, uint32_t guest_addr, uint32_t* out) {
  uint8_t* host = base + guest_addr + REX_PHYS_HOST_OFFSET(guest_addr);
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(host, &mbi, sizeof(mbi))) return false;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
  uint32_t raw;
  std::memcpy(&raw, host, 4);
  *out = std::byteswap(raw);
  return true;
}

// PPC back-chain walk: old r1 at 0(r1), caller LR saved at -8(old r1).
std::string GuestStack(const PPCContext& ctx, uint8_t* base) {
  std::string out;
  uint32_t sp = ctx.r1.u32;
  for (int i = 0; i < 14 && sp >= 0x10000 && sp < 0xA0000000; ++i) {
    uint32_t old_sp, lr;
    if (!SafeLoadU32(base, sp, &old_sp)) break;
    if (old_sp <= sp || old_sp - sp > 0x100000) break;
    if (!SafeLoadU32(base, old_sp - 8, &lr)) break;
    char buf[16];
    std::snprintf(buf, sizeof(buf), " <-%08X", lr);
    out += buf;
    sp = old_sp;
  }
  return out;
}

std::mutex g_mu;
// (guest thread id, start address, start context, return address, call)
using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, std::string>;
std::map<Key, Stat> g_stats;
uint32_t g_frames = 0;

Key MakeKey(uint32_t lr, const char* what) {
  auto* t = rex::system::XThread::GetCurrentThread();
  if (!t) return {0, 0, 0, lr, what};
  return {t->thread_id(), t->creation_params()->start_address,
          t->creation_params()->start_context, lr, what};
}

uint8_t* g_base = nullptr;

void Record(const PPCContext& ctx, const char* what, const uint64_t* timeout_raw,
            const std::string& extra = {}) {
  if (!g_enabled) return;
  std::lock_guard<std::mutex> lock(g_mu);
  Stat& s = g_stats[MakeKey(static_cast<uint32_t>(ctx.lr), what)];
  if (s.calls == 0 && g_base) s.stack = GuestStack(ctx, g_base);
  ++s.calls;
  if (!timeout_raw) {
    ++s.no_timeout;
  } else {
    // NT convention: negative = relative interval, positive = absolute time.
    int64_t t = static_cast<int64_t>(*timeout_raw);
    int64_t rel = t < 0 ? -t : t;
    s.min_timeout = std::min(s.min_timeout, rel);
    s.max_timeout = std::max(s.max_timeout, rel);
  }
  if (!extra.empty()) s.extra = extra;
}

uint64_t ReadTimeout(const PPCContext& ctx, uint8_t* base, uint32_t ptr_reg_value, bool* has) {
  // Off: touch nothing shared (these hooks run on every guest wait).
  if (!g_enabled) {
    *has = false;
    return 0;
  }
  g_base = base;  // for GuestStack(); every hook passes through here
  *has = ptr_reg_value != 0;
  if (!*has) return 0;
  uint64_t be;
  std::memcpy(&be, base + ptr_reg_value, 8);
  (void)ctx;
  return std::byteswap(be);
}

}  // namespace

namespace nhl {
// Tags the calling guest thread with an event (e.g. "VdSwap") in the report.
void ThreadProbeMark(const PPCContext& ctx, const char* what) { Record(ctx, what, nullptr); }

void ThreadProbeOnFrame() {
  if (!g_enabled) return;
  std::lock_guard<std::mutex> lock(g_mu);
  if (++g_frames % 300) return;
  FILE* f = std::fopen("thread_probe.txt", "w");
  if (!f) return;
  std::fprintf(f,
               "# after %u frames: tid start context lr call calls min_ms max_ms infinite extra\n",
               g_frames);
  for (const auto& [key, s] : g_stats) {
    const auto& [tid, start, context, lr, what] = key;
    double mn = s.min_timeout == INT64_MAX ? -1 : s.min_timeout / 10000.0;
    double mx = s.max_timeout == INT64_MIN ? -1 : s.max_timeout / 10000.0;
    std::fprintf(f, "%4u %08X %08X %08X %-26s %10llu %9.3f %9.3f %8llu %s\n", tid, start, context,
                 lr, what.c_str(), (unsigned long long)s.calls, mn, mx,
                 (unsigned long long)s.no_timeout, s.extra.c_str());
    if (!s.stack.empty()) std::fprintf(f, "        stack:%s\n", s.stack.c_str());
  }
  std::fclose(f);
}
}  // namespace nhl

REX_HOOK_RAW(__imp__KeDelayExecutionThread) {
  bool has;
  uint64_t t = ReadTimeout(ctx, base, ctx.r5.u32, &has);
  Record(ctx, "KeDelayExecutionThread", has ? &t : nullptr);
  rex::ppc::HostToGuestFunction<&kx::KeDelayExecutionThread_entry>(ctx, base);
}

REX_HOOK_RAW(__imp__KeWaitForSingleObject) {
  bool has;
  uint64_t t = ReadTimeout(ctx, base, ctx.r7.u32, &has);
  Record(ctx, "KeWaitForSingleObject", has ? &t : nullptr);
  rex::ppc::HostToGuestFunction<&kx::KeWaitForSingleObject_entry>(ctx, base);
  nhl::menu_probe::OnWaitReturned();
}

REX_HOOK_RAW(__imp__NtWaitForSingleObjectEx) {
  bool has;
  uint64_t t = ReadTimeout(ctx, base, ctx.r6.u32, &has);
  Record(ctx, "NtWaitForSingleObjectEx", has ? &t : nullptr);
  rex::ppc::HostToGuestFunction<&kx::NtWaitForSingleObjectEx_entry>(ctx, base);
  nhl::menu_probe::OnWaitReturned();
}

REX_HOOK_RAW(__imp__KeWaitForMultipleObjects) {
  bool has;
  uint64_t t = ReadTimeout(ctx, base, ctx.r9.u32, &has);
  Record(ctx, "KeWaitForMultipleObjects", has ? &t : nullptr);
  rex::ppc::HostToGuestFunction<&kx::KeWaitForMultipleObjects_entry>(ctx, base);
  nhl::menu_probe::OnWaitReturned();
}

REX_HOOK_RAW(__imp__NtYieldExecution) {
  uint64_t zero = 0;
  Record(ctx, "NtYieldExecution", &zero);
  rex::ppc::HostToGuestFunction<&kx::NtYieldExecution_entry>(ctx, base);
}

REX_HOOK_RAW(__imp__NtSetTimerEx) {
  bool has;
  uint64_t t = ReadTimeout(ctx, base, ctx.r4.u32, &has);
  if (g_enabled) {
    Record(ctx, "NtSetTimerEx", has ? &t : nullptr,
           "period_ms=" + std::to_string(ctx.r9.u32) +
               (ctx.r5.u32 ? " apc_routine" : ""));
  }
  rex::ppc::HostToGuestFunction<&kx::NtSetTimerEx_entry>(ctx, base);
}
