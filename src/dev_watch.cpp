// Dev tool: hardware write watchpoints on guest memory, to find which
// recompiled function writes a value (e.g. the skaters-on-ice counts).
//
//   NHL_WATCH=<guest hex address>[:<bytes 1|2|4|8>][,<address>...]   (up to 4)
//
// Every thread gets the addresses in its debug registers (DR0-DR3, break on
// write); every write that changes the value is logged with the call chain that
// made it (host frames, i.e. the sub_XXXXXXXX guest functions, from
// nhllegacy.pdb). Off unless NHL_WATCH is set.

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
#include <unordered_set>
#include <vector>

#include <rex/logging.h>

namespace nhl::dev {
namespace {

struct Watch {
  uint32_t guest = 0;
  uint8_t* host = nullptr;
  int len = 4;
};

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
    if (!(hit & (1ull << i))) continue;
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

}  // namespace

void StartWatch(uint8_t* guest_base) {
  const char* env = std::getenv("NHL_WATCH");
  if (!env || !*env || !guest_base) return;
  std::string list = env;
  for (size_t at = 0; at < list.size() && g_watches.size() < 4;) {
    size_t comma = list.find(',', at);
    if (comma == std::string::npos) comma = list.size();
    const std::string item = list.substr(at, comma - at);
    at = comma + 1;
    Watch w;
    w.guest = uint32_t(std::strtoul(item.c_str(), nullptr, 16));
    if (const size_t colon = item.find(':'); colon != std::string::npos) w.len = std::atoi(item.c_str() + colon + 1);
    w.host = guest_base + w.guest;
    if (w.guest) g_watches.push_back(w);
  }
  if (g_watches.empty()) return;
  AddVectoredExceptionHandler(1, OnException);
  for (const auto& w : g_watches) REXLOG_INFO("[watch] watching {:08X} ({} bytes)", w.guest, w.len);
  std::thread([] {
    std::unordered_set<DWORD> armed;
    const DWORD self = GetCurrentThreadId();
    for (;;) {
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
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }).detach();
}

}  // namespace nhl::dev
