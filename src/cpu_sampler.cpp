// Built-in CPU sampler (no admin rights or external profiler needed).
//
//   NHL_CPU_SAMPLE=<delay seconds>    start sampling this long after launch
//   NHL_CPU_SAMPLE_SECONDS=<n>        sample for n seconds (default 20)
//
// A background thread wakes about every millisecond, briefly suspends each
// other thread of the process, reads its instruction pointer and resumes it.
// Nothing is allocated while a thread is suspended (it may hold the heap lock).
// When the window ends, addresses are resolved to functions through the PDBs
// (DbgHelp) and cpu_samples.txt is written to the working directory: per
// thread, its share of samples and the functions it was executing most often
// (leaf only - no call stacks). Threads that were mostly blocked in the kernel
// show up as wait functions (NtWaitFor*, ZwDelayExecution, ...).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// clang-format off
#include <dbghelp.h>
#include <timeapi.h>
#include <tlhelp32.h>
// clang-format on

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/logging.h>

namespace {

struct ThreadSamples {
  DWORD tid = 0;
  std::string name;
  uint64_t samples = 0;
  std::unordered_map<uint64_t, uint32_t> rips;  // instruction pointer -> count
};

std::string ThreadName(HANDLE h) {
  PWSTR desc = nullptr;
  std::string out;
  if (SUCCEEDED(GetThreadDescription(h, &desc)) && desc) {
    int n = WideCharToMultiByte(CP_UTF8, 0, desc, -1, nullptr, 0, nullptr, nullptr);
    if (n > 1) {
      out.resize(size_t(n - 1));
      WideCharToMultiByte(CP_UTF8, 0, desc, -1, out.data(), n, nullptr, nullptr);
    }
    LocalFree(desc);
  }
  return out;
}

std::vector<DWORD> ListThreads(DWORD self) {
  std::vector<DWORD> out;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) return out;
  THREADENTRY32 te{};
  te.dwSize = sizeof(te);
  const DWORD pid = GetCurrentProcessId();
  if (Thread32First(snap, &te)) {
    do {
      if (te.th32OwnerProcessID == pid && te.th32ThreadID != self) out.push_back(te.th32ThreadID);
    } while (Thread32Next(snap, &te));
  }
  CloseHandle(snap);
  return out;
}

std::string Symbolize(HANDLE process, uint64_t addr) {
  alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512];
  auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
  sym->SizeOfStruct = sizeof(SYMBOL_INFO);
  sym->MaxNameLen = 511;
  DWORD64 disp = 0;
  std::string module;
  IMAGEHLP_MODULE64 mod{};
  mod.SizeOfStruct = sizeof(mod);
  if (SymGetModuleInfo64(process, addr, &mod)) module = mod.ModuleName;
  if (SymFromAddr(process, addr, &disp, sym)) {
    return module + "!" + sym->Name;
  }
  char hex[64];
  std::snprintf(hex, sizeof(hex), "%s+0x%llx", module.empty() ? "?" : module.c_str(),
                (unsigned long long)(module.empty() ? addr : addr - mod.BaseOfImage));
  return hex;
}

void Run(double delay_s, double seconds) {
  std::this_thread::sleep_for(std::chrono::duration<double>(delay_s));
  REXLOG_INFO("[cpu-sample] sampling all threads for {:.0f} s", seconds);
  timeBeginPeriod(1);
  const DWORD self = GetCurrentThreadId();
  std::unordered_map<DWORD, ThreadSamples> threads;
  std::unordered_map<DWORD, HANDLE> handles;
  std::vector<DWORD> tids;
  uint64_t ticks = 0;
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  auto next_list = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() < end) {
    if (std::chrono::steady_clock::now() >= next_list) {
      tids = ListThreads(self);
      for (DWORD tid : tids) {
        if (handles.count(tid)) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                              FALSE, tid);
        if (!h) continue;
        handles[tid] = h;
        ThreadSamples& t = threads[tid];
        t.tid = tid;
        t.name = ThreadName(h);
        t.rips.reserve(4096);
      }
      next_list = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    }
    for (DWORD tid : tids) {
      auto it = handles.find(tid);
      if (it == handles.end()) continue;
      CONTEXT ctx{};
      ctx.ContextFlags = CONTEXT_CONTROL;
      if (SuspendThread(it->second) == DWORD(-1)) continue;
      const BOOL ok = GetThreadContext(it->second, &ctx);
      ResumeThread(it->second);
      if (!ok) continue;
      ThreadSamples& t = threads[tid];
      ++t.samples;
      ++t.rips[ctx.Rip];
    }
    ++ticks;
    Sleep(1);
  }
  timeEndPeriod(1);
  for (auto& [tid, h] : handles) CloseHandle(h);
  REXLOG_INFO("[cpu-sample] {} ticks taken; resolving symbols", ticks);

  HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
  SymInitialize(process, nullptr, TRUE);

  std::vector<ThreadSamples*> order;
  for (auto& [tid, t] : threads) {
    if (t.samples) order.push_back(&t);
  }
  // Busiest first: threads ranked by samples not in a wait function.
  std::unordered_map<uint64_t, std::string> names;
  auto name_of = [&](uint64_t rip) -> const std::string& {
    auto it = names.find(rip);
    if (it == names.end()) it = names.emplace(rip, Symbolize(process, rip)).first;
    return it->second;
  };
  auto is_wait = [](const std::string& n) {
    return n.find("ntdll!Nt") != std::string::npos || n.find("ntdll!Zw") != std::string::npos ||
           n.find("win32u!") != std::string::npos;
  };
  std::unordered_map<const ThreadSamples*, uint64_t> busy;
  for (ThreadSamples* t : order) {
    uint64_t b = 0;
    for (auto& [rip, n] : t->rips) {
      if (!is_wait(name_of(rip))) b += n;
    }
    busy[t] = b;
  }
  std::sort(order.begin(), order.end(),
            [&](const ThreadSamples* a, const ThreadSamples* b) { return busy[a] > busy[b]; });

  FILE* f = std::fopen("cpu_samples.txt", "w");
  if (!f) {
    REXLOG_ERROR("[cpu-sample] cannot write cpu_samples.txt");
    return;
  }
  std::fprintf(f, "# %llu ticks over %.0f s (~%.0f Hz). Per thread: share of ticks spent running\n"
               "# (not in a kernel wait), then the leaf functions it was executing.\n\n",
               (unsigned long long)ticks, seconds, ticks / seconds);
  for (ThreadSamples* t : order) {
    if (busy[t] * 100 < ticks) continue;  // under 1% busy: skip
    std::fprintf(f, "== thread %lu \"%s\": busy %.1f%% of ticks\n", t->tid, t->name.c_str(),
                 100.0 * double(busy[t]) / double(ticks));
    std::unordered_map<std::string, uint64_t> by_func;
    for (auto& [rip, n] : t->rips) by_func[name_of(rip)] += n;
    std::vector<std::pair<uint64_t, std::string>> funcs;
    for (auto& [name, n] : by_func) funcs.emplace_back(n, name);
    std::sort(funcs.rbegin(), funcs.rend());
    for (size_t i = 0; i < funcs.size() && i < 40; ++i) {
      std::fprintf(f, "  %6.2f%%  %s\n", 100.0 * double(funcs[i].first) / double(t->samples),
                   funcs[i].second.c_str());
    }
    std::fprintf(f, "\n");
  }
  std::fclose(f);
  SymCleanup(process);
  REXLOG_INFO("[cpu-sample] wrote cpu_samples.txt");
}

const bool g_started = [] {
  const char* v = std::getenv("NHL_CPU_SAMPLE");
  if (!v || !*v) return false;
  const double delay = std::atof(v);
  const char* s = std::getenv("NHL_CPU_SAMPLE_SECONDS");
  const double seconds = (s && *s) ? std::max(1.0, std::atof(s)) : 20.0;
  std::thread([delay, seconds] { Run(delay, seconds); }).detach();
  return true;
}();

}  // namespace
