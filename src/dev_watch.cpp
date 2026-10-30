// Dev tool: hardware write watchpoints on guest memory, to find which
// recompiled function writes a value (e.g. the skaters-on-ice counts).
//
//   NHL_WATCH=<guest hex address>[:<bytes 1|2|4|8>][,<address>...]   (up to 4)
//
// An address *<pointer>+<offset> (hex) watches the guest pointer's target plus
// the offset, armed once the pointer is set and re-armed when it changes (heap
// objects).
//
// Every thread gets the addresses in its debug registers (DR0-DR3, break on
// write); every write that changes the value is logged with the call chain that
// made it (host frames, i.e. the sub_XXXXXXXX guest functions, from
// nhllegacy.pdb). Off unless NHL_WATCH is set.
//
//   NHL_SAMPLE=<ms>
//
// Every <ms>, each thread running guest code is paused for a moment and its
// guest call chain logged when it differs from the last one: where a screen
// that waits forever is waiting.

#include "src/dev_watch.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/logging.h>

namespace nhl::dev {
namespace {

struct Watch {
  uint32_t guest = 0;
  uint8_t* host = nullptr;
  int len = 4;
  uint32_t pointer = 0;  // *pointer+offset: guest = [pointer] + offset
  uint32_t offset = 0;
};

uint8_t* g_guest_base = nullptr;

std::vector<Watch> g_watches;
std::mutex g_seen_mutex;
uint32_t g_last[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};  // last value logged per watch
int g_logged = 0;

uint32_t LoadBE(const uint8_t* p, int len) {
  uint32_t v = 0;
  for (int i = 0; i < len && i < 4; ++i) v = (v << 8) | p[i];
  return v;
}

std::string SymbolOf(DWORD64 address) {
  static std::once_flag once;
  std::call_once(once, [] {
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(GetCurrentProcess(), nullptr, TRUE);
  });
  alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256] = {};
  auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
  sym->SizeOfStruct = sizeof(SYMBOL_INFO);
  sym->MaxNameLen = 255;
  DWORD64 displacement = 0;
  if (SymFromAddr(GetCurrentProcess(), address, &displacement, sym))
    return std::string(sym->Name) + "+0x" + std::to_string(displacement);
  return "?";
}

// "sub_A <- sub_B <- ..." for the code that wrote (the host stack, up to 6 frames).
std::string Chain(const CONTEXT& start) {
  CONTEXT c = start;
  STACKFRAME64 f{};
  f.AddrPC.Offset = c.Rip;
  f.AddrPC.Mode = AddrModeFlat;
  f.AddrFrame.Offset = c.Rbp;
  f.AddrFrame.Mode = AddrModeFlat;
  f.AddrStack.Offset = c.Rsp;
  f.AddrStack.Mode = AddrModeFlat;
  std::string out;
  for (int i = 0; i < 6; ++i) {
    if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), GetCurrentThread(), &f, &c, nullptr,
                     SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || !f.AddrPC.Offset)
      break;
    std::string name = SymbolOf(f.AddrPC.Offset);
    if (const size_t plus = name.find('+'); plus != std::string::npos) name.resize(plus);
    if (name.rfind("__imp__", 0) == 0) name = name.substr(7);
    out += (out.empty() ? "" : " <- ") + name;
  }
  return out;
}

LONG CALLBACK OnException(EXCEPTION_POINTERS* info) {
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* c = info->ContextRecord;
  const DWORD64 hit = c->Dr6 & 0xF;
  if (!hit) return EXCEPTION_CONTINUE_SEARCH;
  c->Dr6 = 0;
  for (size_t i = 0; i < g_watches.size(); ++i) {
    if (!(hit & (1ull << i)) || !g_watches[i].host) continue;
    const uint32_t value = LoadBE(g_watches[i].host, g_watches[i].len);
    {
      std::lock_guard lock(g_seen_mutex);
      if (value == g_last[i] || g_logged >= 2000) continue;
      g_last[i] = value;
      ++g_logged;
    }
    REXLOG_INFO("[watch] {:08X} <- {} by {}", g_watches[i].guest, value, Chain(*c));
  }
  return EXCEPTION_CONTINUE_EXECUTION;
}

void Arm(DWORD tid) {
  HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
  if (!t) return;
  if (SuspendThread(t) != DWORD(-1)) {
    CONTEXT c{};
    c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (GetThreadContext(t, &c)) {
      DWORD64* dr[4] = {&c.Dr0, &c.Dr1, &c.Dr2, &c.Dr3};
      c.Dr7 = 0;
      for (size_t i = 0; i < g_watches.size() && i < 4; ++i) {
        if (!g_watches[i].host) continue;
        *dr[i] = reinterpret_cast<DWORD64>(g_watches[i].host);
        const DWORD64 len = g_watches[i].len == 1 ? 0 : g_watches[i].len == 2 ? 1 : g_watches[i].len == 8 ? 2 : 3;
        c.Dr7 |= (1ull << (i * 2)) | (1ull << (16 + i * 4)) | (len << (18 + i * 4));  // local, write
      }
      SetThreadContext(t, &c);
    }
    ResumeThread(t);
  }
  CloseHandle(t);
}

// The return addresses on a paused thread's stack (RtlVirtualUnwind: no locks or
// allocation, so the paused thread may hold any of them).
int Unwind(CONTEXT c, DWORD64* out, int max) {
  int n = 0;
  while (n < max && c.Rip) {
    out[n++] = c.Rip;
    DWORD64 image = 0;
    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &image, nullptr);
    if (!fn) {  // leaf: the return address is at rsp
      c.Rip = *reinterpret_cast<DWORD64*>(c.Rsp);
      c.Rsp += 8;
      continue;
    }
    void* handler_data = nullptr;
    DWORD64 frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &handler_data, &frame, nullptr);
  }
  return n;
}

void StartSample() {
  const char* env = std::getenv("NHL_SAMPLE");
  const int ms = env ? std::atoi(env) : 0;
  if (ms <= 0) return;
  REXLOG_INFO("[sample] every {} ms", ms);
  std::thread([ms] {
    const DWORD self = GetCurrentThreadId();
    const HMODULE exe = GetModuleHandleW(nullptr);
    std::unordered_map<DWORD, std::string> last;
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      THREADENTRY32 te{sizeof(te)};
      std::vector<DWORD> tids;
      if (snap != INVALID_HANDLE_VALUE && Thread32First(snap, &te)) {
        do {
          if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != self)
            tids.push_back(te.th32ThreadID);
        } while (Thread32Next(snap, &te));
      }
      if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
      for (DWORD tid : tids) {
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
        if (!t) continue;
        DWORD64 pcs[96];
        int n = 0;
        if (SuspendThread(t) != DWORD(-1)) {
          CONTEXT c{};
          c.ContextFlags = CONTEXT_FULL;
          if (GetThreadContext(t, &c)) n = Unwind(c, pcs, 96);
          ResumeThread(t);
        }
        CloseHandle(t);
        std::string chain;
        int guest = 0;
        for (int i = 0; i < n && guest < 24; ++i) {
          HMODULE mod = nullptr;
          if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  reinterpret_cast<LPCWSTR>(pcs[i]), &mod) || mod != exe)
            continue;
          std::string name = SymbolOf(pcs[i]);
          if (const size_t plus = name.find('+'); plus != std::string::npos) name.resize(plus);
          if (name.rfind("__imp__", 0) == 0) name = name.substr(7);
          if (name.rfind("sub_", 0) != 0) continue;
          chain += (chain.empty() ? "" : " <- ") + name;
          ++guest;
        }
        if (chain.empty() || last[tid] == chain) continue;
        last[tid] = chain;
        REXLOG_INFO("[sample] t{}: {}", tid, chain);
      }
    }
  }).detach();
}

}  // namespace

std::string GuestCallers(int max) {
  CONTEXT c{};
  RtlCaptureContext(&c);
  DWORD64 pcs[96];
  const int n = Unwind(c, pcs, 96);
  const HMODULE exe = GetModuleHandleW(nullptr);
  std::string chain;
  int guest = 0;
  for (int i = 0; i < n && guest < max; ++i) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(pcs[i]), &mod) || mod != exe)
      continue;
    std::string name = SymbolOf(pcs[i]);
    if (const size_t plus = name.find('+'); plus != std::string::npos) name.resize(plus);
    if (name.rfind("__imp__", 0) == 0) name = name.substr(7);
    if (name.rfind("sub_", 0) != 0) continue;
    chain += (chain.empty() ? "" : " <- ") + name;
    ++guest;
  }
  return chain;
}

void StartWatch(uint8_t* guest_base) {
  StartSample();
  const char* env = std::getenv("NHL_WATCH");
  if (!env || !*env || !guest_base) return;
  std::string list = env;
  for (size_t at = 0; at < list.size() && g_watches.size() < 4;) {
    size_t comma = list.find(',', at);
    if (comma == std::string::npos) comma = list.size();
    const std::string item = list.substr(at, comma - at);
    at = comma + 1;
    Watch w;
    if (const size_t colon = item.find(':'); colon != std::string::npos) w.len = std::atoi(item.c_str() + colon + 1);
    if (item[0] == '*') {
      char* end = nullptr;
      w.pointer = uint32_t(std::strtoul(item.c_str() + 1, &end, 16));
      if (end && *end == '+') w.offset = uint32_t(std::strtoul(end + 1, nullptr, 16));
      if (w.pointer) g_watches.push_back(w);
      continue;
    }
    w.guest = uint32_t(std::strtoul(item.c_str(), nullptr, 16));
    w.host = guest_base + w.guest;
    if (w.guest) g_watches.push_back(w);
  }
  if (g_watches.empty()) return;
  g_guest_base = guest_base;
  AddVectoredExceptionHandler(1, OnException);
  for (const auto& w : g_watches)
    REXLOG_INFO("[watch] watching {:08X} *{:08X}+{:X} ({} bytes)", w.guest, w.pointer, w.offset, w.len);
  std::thread([] {
    std::unordered_set<DWORD> armed;
    const DWORD self = GetCurrentThreadId();
    for (;;) {
      bool moved = false;
      for (auto& w : g_watches) {
        if (!w.pointer) continue;
        const uint32_t target = LoadBE(g_guest_base + w.pointer, 4);
        const uint32_t guest = target ? target + w.offset : 0;
        if (guest == w.guest) continue;
        w.guest = guest;
        w.host = guest ? g_guest_base + guest : nullptr;
        moved = true;
        REXLOG_INFO("[watch] *{:08X}+{:X} is now {:08X}", w.pointer, w.offset, guest);
      }
      if (moved) armed.clear();
      HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      THREADENTRY32 te{sizeof(te)};
      if (snap != INVALID_HANDLE_VALUE && Thread32First(snap, &te)) {
        do {
          if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != self &&
              armed.insert(te.th32ThreadID).second)
            Arm(te.th32ThreadID);
        } while (Thread32Next(snap, &te));
      }
      if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }).detach();
}

}  // namespace nhl::dev
