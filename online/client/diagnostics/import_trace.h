// Shared body of the generated import tracer (tools/codegen/gen_import_trace.py).
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <string_view>

#include <rex/hook.h>
#include <rex/logging.h>

namespace nhl::import_trace {

extern const int kCount;

using PPCFn = void (*)(PPCContext&, uint8_t*);

inline PPCFn SdkImport(const char* name) {
  static HMODULE runtime = [] {
    HMODULE m = GetModuleHandleA("rexruntimerd.dll");
    return m ? m : GetModuleHandleA("rexruntime.dll");
  }();
  return runtime ? reinterpret_cast<PPCFn>(GetProcAddress(runtime, name)) : nullptr;
}

inline uint32_t FirstN() {
  static const uint32_t n = [] {
    if (!std::getenv("NHL_IMPORT_TRACE")) return 0u;
    const char* f = std::getenv("NHL_IMPORT_TRACE_FIRST");
    return f && *f ? uint32_t(std::atoi(f)) : 4u;
  }();
  return n;
}

inline void Call(const char* name, const char* sym, int id, PPCContext& ctx, uint8_t* base) {
  static std::atomic<PPCFn> fns[1024];
  static std::atomic<uint32_t> counts[1024];
  PPCFn fn = fns[id].load(std::memory_order_relaxed);
  if (!fn) {
    fn = SdkImport(sym);
    if (!fn) {
      REXLOG_ERROR("[imports] rexruntime does not export {}", sym);
      ctx.r3.u64 = 0;
      return;
    }
    fns[id].store(fn, std::memory_order_relaxed);
  }
  const uint32_t first = FirstN();
  if (!first) return fn(ctx, base);
  // NHL_IMPORT_TRACE_ONLY=<name>,<name>,...: only these imports are logged.
  static const char* only = std::getenv("NHL_IMPORT_TRACE_ONLY");
  if (only && *only) {
    const std::string_view list(only), n(name);
    bool listed = false;
    for (size_t at = 0; at <= list.size();) {
      const size_t comma = std::min(list.find(',', at), list.size());
      if (list.substr(at, comma - at) == n) listed = true;
      at = comma + 1;
    }
    if (!listed) return fn(ctx, base);
  }
  const uint32_t n = counts[id].fetch_add(1, std::memory_order_relaxed);
  if (n >= first) return fn(ctx, base);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  const uint32_t lr = uint32_t(ctx.lr);
  fn(ctx, base);
  REXLOG_INFO("[imports] #{} {}({:08X}, {:08X}, {:08X}, {:08X}, {:08X}, {:08X}) -> {:08X} lr {:08X}",
              n, name, a[0], a[1], a[2], a[3], a[4], a[5], ctx.r3.u32, lr);
}

}  // namespace nhl::import_trace
