// Dev aid for the "robotic gameplay audio" investigation (branch fix/robotic-audio).
//
// The game's mixer frame (sub_830A93D8) hands work to the mixer thread pool through
// sub_830A7EE8(state, arg): it pops nodes {job, next} from the list at state+616 and
// runs each job through its vtable (+12 = job count/split, +0 = run(job, arg)).
// The per-voice kernel (where each voice's gain / pan / pitch is applied) is one of
// those +0 targets. NHL_AUDIO_JOBS=1 logs, every 5 s, each distinct job vtable seen
// with its +0 / +12 targets and how often it was dispatched.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_830A7EE8);

namespace {

struct JobStats {
  uint32_t run = 0, count = 0;
  uint64_t seen = 0;
  std::set<uint32_t> objects;                     // distinct job objects
  std::map<uint64_t, uint64_t> children;          // (field<<32 | target) -> times seen
};

// Child objects each node type calls through (field offset, vtable slot); from the
// run functions sub_830CA748 / sub_830CA988 / sub_830CC8B8.
constexpr struct { uint32_t field, slot; } kChildren[] = {
    {8, 40}, {128, 20}, {256, 40}, {256, 44}, {268, 28}};

std::mutex g_mutex;
std::map<uint32_t, JobStats> g_jobs;  // keyed by job vtable
std::chrono::steady_clock::time_point g_last_dump;

// Candidate kernels (Codex static scan): call counts, last caller and object.
struct CallStats {
  uint64_t calls = 0;
  uint32_t lr = 0, r3 = 0;
};
std::map<uint32_t, CallStats> g_calls;
bool Enabled() {
  static const bool on = std::getenv("NHL_AUDIO_JOBS") != nullptr;
  return on;
}

void RecordJobs(uint32_t state, uint8_t* base) {
  std::lock_guard lock(g_mutex);
  // The list is shared by both mixer threads; walk it defensively (bounded).
  uint32_t node = REX_LOAD_U32(state + 616);
  for (int i = 0; node && i < 256; ++i) {
    const uint32_t job = REX_LOAD_U32(node + 0);
    if (job) {
      const uint32_t vtable = REX_LOAD_U32(job + 0);
      auto& s = g_jobs[vtable];
      if (!s.seen) {
        s.run = REX_LOAD_U32(vtable + 0);
        s.count = REX_LOAD_U32(vtable + 12);
      }
      ++s.seen;
      if (s.objects.size() < 4096) s.objects.insert(job);
      for (const auto& c : kChildren) {
        const uint32_t child = REX_LOAD_U32(job + c.field);
        if (child < 0x40000000 || child >= 0xC0000000) continue;  // not a heap pointer
        const uint32_t vt = REX_LOAD_U32(child + 0);
        if (vt < 0x82000000 || vt >= 0x84000000) continue;
        const uint32_t fn = REX_LOAD_U32(vt + c.slot);
        ++s.children[(uint64_t(c.field) << 40) | (uint64_t(c.slot) << 32) | fn];
      }
      // Function pointers sub_8309A360 calls out of the processor object (node+8).
      const uint32_t proc = REX_LOAD_U32(job + 8);
      if (proc >= 0x40000000 && proc < 0xC0000000)
        for (uint32_t off : {172u, 228u, 232u})
          ++s.children[(uint64_t(1000 + off) << 40) | REX_LOAD_U32(proc + off)];
    }
    node = REX_LOAD_U32(node + 4);
  }
  const auto now = std::chrono::steady_clock::now();
  if (now - g_last_dump < std::chrono::seconds(5)) return;
  g_last_dump = now;
  for (const auto& [vtable, s] : g_jobs)
    REXLOG_INFO("[audio-jobs] vtable {:08X} run {:08X} count {:08X} seen {}", vtable, s.run,
                s.count, s.seen);
  for (const auto& [vtable, s] : g_jobs) {
    REXLOG_INFO("[audio-jobs]   {:08X}: {} distinct objects", vtable, s.objects.size());
    for (const auto& [key, n] : s.children)
      REXLOG_INFO("[audio-jobs]   {:08X}: +{} slot +{} -> {:08X} x{}", vtable, key >> 40,
                  (key >> 32) & 0xFF, uint32_t(key), n);
  }
  for (const auto& [fn, s] : g_calls)
    REXLOG_INFO("[audio-calls] {:08X} calls {} lr {:08X} r3 {:08X}", fn, s.calls, s.lr, s.r3);
}


void RecordCall(uint32_t fn, const PPCContext& ctx) {
  std::lock_guard lock(g_mutex);
  auto& s = g_calls[fn];
  ++s.calls;
  s.lr = uint32_t(ctx.lr);
  s.r3 = ctx.r3.u32;
}

}  // namespace

void ProfRegister();
extern "C" REX_FUNC(sub_830A7EE8) {
  ProfRegister();
  if (Enabled()) RecordJobs(ctx.r3.u32, base);
  __imp__sub_830A7EE8(ctx, base);
}

#define NHL_AUDIO_PROBE_CALL(addr)                         \
  REX_EXTERN(__imp__sub_##addr);                           \
  extern "C" REX_FUNC(sub_##addr) {                        \
    if (Enabled()) RecordCall(0x##addr, ctx);              \
    __imp__sub_##addr(ctx, base);                          \
  }
NHL_AUDIO_PROBE_CALL(830B0D70)
NHL_AUDIO_PROBE_CALL(830AE7D0)
NHL_AUDIO_PROBE_CALL(830B88E0)


// NHL_MIX_DUMP=<file.wav>: record the game's 5.1 mix exactly as submitted to the
// SDK (sub_830ABBF8 copies the mixer's interleaved frame into a planar 6 x 256
// float buffer, post-processes it with sub_830AB9B0(state, buffer), then submits
// it). 48 kHz, 6-channel float WAV, all of the run. Used to measure the
// frame-rate envelope modulation without listening.
REX_EXTERN(__imp__sub_830AB9B0);
namespace {
FILE* g_mix_file = nullptr;
uint64_t g_mix_frames = 0;
void WriteWavHeader(FILE* f, uint64_t frames) {
  const uint32_t data = uint32_t(frames * 6 * 4);
  auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
  auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
  std::fseek(f, 0, SEEK_SET);
  std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
  u32(16); u16(3); u16(6); u32(48000); u32(48000 * 24); u16(24); u16(32);
  std::fwrite("data", 1, 4, f); u32(data);
  std::fseek(f, 0, SEEK_END);
}
// NHL_MIX_STAMPS=<file> (with NHL_MIX_DUMP): binary {u32 kind, u32 index, i64 ns}
// records on one steady clock: kind 0 = mix block <index> written to the WAV
// (256 samples), kind 1 = the game's D3D Swap (sub_827F0F38, one per rendered
// frame). Maps every frame boundary onto the WAV's sample clock so the audio
// envelope can be folded by frame phase.
FILE* g_stamp_file = nullptr;
std::mutex g_stamp_mutex;
void MixStamp(uint32_t kind, uint32_t index) {
  static const char* path = std::getenv("NHL_MIX_STAMPS");
  if (!path) return;
  if (kind != 0 && !g_mix_file) return;  // frames only once the WAV is running
  struct { uint32_t kind, index; int64_t ns; } rec{kind, index,
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count()};
  std::lock_guard lock(g_stamp_mutex);
  if (!g_stamp_file) {
    g_stamp_file = std::fopen(path, "wb");
    if (!g_stamp_file) { path = nullptr; return; }
  }
  std::fwrite(&rec, sizeof(rec), 1, g_stamp_file);
  if (kind == 0 && index % 188 == 0) std::fflush(g_stamp_file);
}
void DumpMix(uint32_t buffer, uint8_t* base) {
  static const char* path = std::getenv("NHL_MIX_DUMP");
  if (!path) return;
  if (!g_mix_file) {
    g_mix_file = std::fopen(path, "wb");
    if (!g_mix_file) { path = nullptr; return; }
    WriteWavHeader(g_mix_file, 0);
    REXLOG_INFO("[audio-mixdump] start");  // aligns the WAV with [nhl-vk-fps] lines
  }
  float out[256 * 6];
  for (int s = 0; s < 256; ++s)
    for (int c = 0; c < 6; ++c) {
      const uint32_t v = REX_LOAD_U32(buffer + (c * 256 + s) * 4);
      std::memcpy(&out[s * 6 + c], &v, 4);
    }
  std::fwrite(out, sizeof(out), 1, g_mix_file);
  MixStamp(0, uint32_t(g_mix_frames / 256));
  g_mix_frames += 256;
  if ((g_mix_frames / 256) % 188 == 0) {  // ~1 s: keep the header valid if killed
    WriteWavHeader(g_mix_file, g_mix_frames);
    std::fflush(g_mix_file);
  }
}
}  // namespace

REX_EXTERN(__imp__sub_827F0F38);
extern "C" REX_FUNC(sub_827F0F38) {
  MixStamp(1, 0);
  __imp__sub_827F0F38(ctx, base);
}

extern "C" REX_FUNC(sub_830AB9B0) {
  const uint32_t buffer = ctx.r4.u32;
  __imp__sub_830AB9B0(ctx, base);
  DumpMix(buffer, base);
}

// NHL_AUDIO_PROF=1: sampling profiler of the game's mixer threads (every thread that
// runs the mixer frame sub_830A93D8 or the job dispatch sub_830A7EE8). Every 10 s it
// logs the hottest host functions (the recompiled guest functions are named
// sub_XXXXXXXX in nhllegacy.pdb), to find where voices are actually mixed.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#pragma comment(lib, "dbghelp.lib")
#include <algorithm>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

REX_EXTERN(__imp__sub_830A93D8);
namespace {
std::mutex g_prof_mutex;
std::set<DWORD> g_prof_tids;

bool ProfEnabled() {
  static const bool on = std::getenv("NHL_AUDIO_PROF") != nullptr;
  return on;
}

void ProfThread() {
  HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  SymInitialize(process, nullptr, TRUE);
  // NHL_AUDIO_PROF=all samples every thread, keeping only audio-engine code.
  static const bool all = std::string(std::getenv("NHL_AUDIO_PROF")) == "all";
  std::unordered_map<DWORD, std::unordered_map<uint64_t, uint64_t>> hits;
  auto last_enum = std::chrono::steady_clock::now() - std::chrono::seconds(10);
  std::set<DWORD> all_tids;
  std::unordered_map<DWORD, HANDLE> handles;
  uint64_t samples = 0;
  auto last = std::chrono::steady_clock::now();
  for (;;) {
    std::this_thread::sleep_for(std::chrono::microseconds(500));
    std::vector<DWORD> tids;
    if (all) {
      if (std::chrono::steady_clock::now() - last_enum > std::chrono::seconds(2)) {
        last_enum = std::chrono::steady_clock::now();
        all_tids.clear();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 te{sizeof(te)};
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
          if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != GetCurrentThreadId())
            all_tids.insert(te.th32ThreadID);
        CloseHandle(snap);
      }
      tids.assign(all_tids.begin(), all_tids.end());
    } else {
      std::lock_guard lock(g_prof_mutex);
      tids.assign(g_prof_tids.begin(), g_prof_tids.end());
    }
    for (DWORD tid : tids) {
      HANDLE& h = handles[tid];
      if (!h) h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, tid);
      if (!h || SuspendThread(h) == DWORD(-1)) continue;
      CONTEXT c{};
      c.ContextFlags = CONTEXT_CONTROL;
      if (GetThreadContext(h, &c)) {
        ++hits[tid][c.Rip];
        ++samples;
      }
      ResumeThread(h);
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(10)) continue;
    last = now;
    std::unordered_map<std::string, uint64_t> by_fn;
    std::map<DWORD, uint64_t> audio_by_tid;
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
    static std::unordered_map<uint64_t, std::string> names;
    for (const auto& [tid, per] : hits)
      for (const auto& [rip, n] : per) {
        auto it = names.find(rip);
        if (it == names.end()) {
          auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
          sym->SizeOfStruct = sizeof(SYMBOL_INFO);
          sym->MaxNameLen = 255;
          DWORD64 disp = 0;
          it = names.emplace(rip, SymFromAddr(process, rip, &disp, sym) ? std::string(sym->Name) : "?").first;
        }
        const std::string& name = it->second;
        if (all) {
          // Guest code only (recompiled functions are named sub_XXXXXXXX).
          if (name.find("sub_8") == std::string::npos) continue;
          audio_by_tid[tid] += n;
          by_fn[name + " t" + std::to_string(tid)] += n;
          continue;
        }
        by_fn[name] += n;
      }
    for (const auto& [tid, n] : audio_by_tid)
      REXLOG_INFO("[audio-prof] thread {} audio samples {}", tid, n);
    std::vector<std::pair<uint64_t, std::string>> top;
    for (auto& [name, n] : by_fn) top.emplace_back(n, name);
    std::sort(top.rbegin(), top.rend());
    REXLOG_INFO("[audio-prof] {} samples on {} threads", samples, tids.size());
    for (size_t i = 0; i < top.size() && i < 80; ++i)
      REXLOG_INFO("[audio-prof] {:8} {}", top[i].first, top[i].second);
  }
}

}  // namespace

void ProfRegister() {
  if (!ProfEnabled()) return;
  thread_local bool registered = false;
  if (registered) return;
  registered = true;
  std::lock_guard lock(g_prof_mutex);
  static bool started = false;
  if (!started) {
    started = true;
    std::thread(ProfThread).detach();
  }
  g_prof_tids.insert(GetCurrentThreadId());
}

extern "C" REX_FUNC(sub_830A93D8) {
  ProfRegister();
  __imp__sub_830A93D8(ctx, base);
}
#endif

// NHL_AUDIO_GAIN=1: statistics of the voice engine's mix-accumulate kernel
// sub_825CB958(dst r3, src r4, -, count r6, gain f1): dst[i] += src[i] * gain, one
// constant gain per call (no per-sample ramp). Per (caller, dst) it counts calls,
// gain changes and the mean relative step, logged every 5 s.
REX_EXTERN(__imp__sub_825CB958);
namespace {
struct GainStats {
  uint64_t calls = 0, changes = 0, samples = 0;
  double rel_step = 0;
  float last = 0;
  uint32_t count = 0, src = 0;
};
std::mutex g_gain_mutex;
std::map<uint64_t, GainStats> g_gain;
std::chrono::steady_clock::time_point g_gain_dump;
void RecordGain(const PPCContext& ctx) {
  static const bool on = std::getenv("NHL_AUDIO_GAIN") != nullptr;
  if (!on) return;
  std::lock_guard lock(g_gain_mutex);
  const float gain = float(ctx.f1.f64);
  auto& s = g_gain[(uint64_t(uint32_t(ctx.lr)) << 32) | ctx.r3.u32];
  if (s.calls && gain != s.last) {
    ++s.changes;
    const float ref = std::max(std::abs(gain), std::abs(s.last));
    if (ref > 1e-6f) s.rel_step += std::abs(gain - s.last) / ref;
  }
  ++s.calls;
  s.last = gain;
  s.count = ctx.r6.u32;
  s.src = ctx.r4.u32;
  const auto now = std::chrono::steady_clock::now();
  if (now - g_gain_dump < std::chrono::seconds(5)) return;
  g_gain_dump = now;
  for (const auto& [key, g] : g_gain)
    if (g.calls > 100)
      REXLOG_INFO("[audio-gain] lr {:08X} dst {:08X} src {:08X} n {} calls {} changes {} mean_rel_step {:.4f} last {:.4f}",
                  uint32_t(key >> 32), uint32_t(key), g.src, g.count, g.calls, g.changes,
                  g.changes ? g.rel_step / g.changes : 0.0, g.last);
}
}  // namespace

extern "C" REX_FUNC(sub_825CB958) {
  RecordGain(ctx);
  __imp__sub_825CB958(ctx, base);
}

// NHL_AUDIO_ARGS=1: call rate + the first calls' arguments of voice-engine functions.
namespace {
struct ArgStats {
  uint64_t calls = 0;
  std::set<uint32_t> objs;
};
std::mutex g_args_mutex;
std::map<uint32_t, ArgStats> g_args;
std::chrono::steady_clock::time_point g_args_dump;
void RecordArgs(uint32_t fn, const PPCContext& ctx) {
  static const bool on = std::getenv("NHL_AUDIO_ARGS") != nullptr;
  if (!on) return;
  std::lock_guard lock(g_args_mutex);
  auto& s = g_args[fn];
  if (s.calls < 6)
    REXLOG_INFO("[audio-args] {:08X} lr {:08X} r3 {:08X} r4 {:08X} r5 {:08X} r6 {:08X} r7 {:08X} r8 {:08X} f1 {} f2 {} f3 {}",
                fn, uint32_t(ctx.lr), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                ctx.r8.u32, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64);
  ++s.calls;
  if (s.objs.size() < 512) s.objs.insert(ctx.r3.u32);
  const auto now = std::chrono::steady_clock::now();
  if (now - g_args_dump < std::chrono::seconds(10)) return;
  g_args_dump = now;
  for (const auto& [f, a] : g_args)
    REXLOG_INFO("[audio-args] {:08X} calls {} distinct r3 {}", f, a.calls, a.objs.size());
}
}  // namespace
#define NHL_AUDIO_ARGS_HOOK(addr)              \
  REX_EXTERN(__imp__sub_##addr);               \
  extern "C" REX_FUNC(sub_##addr) {            \
    RecordArgs(0x##addr, ctx);                 \
    __imp__sub_##addr(ctx, base);              \
  }


NHL_AUDIO_ARGS_HOOK(825C5CC0)
NHL_AUDIO_ARGS_HOOK(825C6818)





NHL_AUDIO_ARGS_HOOK(825D52A8)


// NHL_AUDIO_GAINLOG=<file>: raw log of every call to the voice gain stage
// sub_825C3300(dst r3, src r4, ..., gain f1, delta f2): dst = src * gain, ramping
// f1 -> f1+f2 over the first 64 samples of the 256-sample block. Starts
// NHL_AUDIO_GAINLOG_DELAY seconds (default 150) after the first call, lasts 20 s.
// Record: u32 lr, r3..r8, r25..r31, host ms; f32 f1, f2 (all little endian).
REX_EXTERN(__imp__sub_825C3300);
namespace {
void LogGainCall(const PPCContext& ctx, uint32_t fn = 0x825C3300) {
  static const char* path = std::getenv("NHL_AUDIO_GAINLOG");
  if (!path) return;
  static std::mutex m;
  static FILE* file = nullptr;
  static std::chrono::steady_clock::time_point first;
  static bool done = false;
  std::lock_guard lock(m);
  if (done) return;
  const auto now = std::chrono::steady_clock::now();
  if (first.time_since_epoch().count() == 0) first = now;
  static const int delay = std::getenv("NHL_AUDIO_GAINLOG_DELAY") ? std::atoi(std::getenv("NHL_AUDIO_GAINLOG_DELAY")) : 150;
  const auto t = std::chrono::duration_cast<std::chrono::milliseconds>(now - first).count();
  if (t < delay * 1000) return;
  if (t > (delay + 20) * 1000) {
    if (file) std::fclose(file);
    done = true;
    REXLOG_INFO("[audio-gainlog] done");
    return;
  }
  if (!file) file = std::fopen(path, "wb");
  if (!file) { done = true; return; }
  uint32_t rec[16] = {uint32_t(ctx.lr), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                      ctx.r8.u32, ctx.r25.u32, ctx.r26.u32, ctx.r27.u32, ctx.r28.u32, ctx.r29.u32,
                      ctx.r30.u32, ctx.r31.u32, uint32_t(t), fn};
  float g[3] = {float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64)};
  std::fwrite(rec, 4, 16, file);
  std::fwrite(g, 4, 3, file);
}
}  // namespace

extern "C" REX_FUNC(sub_825C3300) {
  LogGainCall(ctx);
  __imp__sub_825C3300(ctx, base);
}
#define NHL_AUDIO_RAWLOG_HOOK(addr)            \
  REX_EXTERN(__imp__sub_##addr);               \
  extern "C" REX_FUNC(sub_##addr) {            \
    LogGainCall(ctx, 0x##addr);                \
    __imp__sub_##addr(ctx, base);              \
  }
NHL_AUDIO_RAWLOG_HOOK(825CAE60)  // resampler: f1 = pitch ratio
NHL_AUDIO_RAWLOG_HOOK(825CA788)  // per-voice IIR filter: f1..f3 coefficients?
NHL_AUDIO_RAWLOG_HOOK(825D1AB0)
NHL_AUDIO_RAWLOG_HOOK(825C1238)
NHL_AUDIO_RAWLOG_HOOK(825C95B0)
NHL_AUDIO_RAWLOG_HOOK(825D1898)

// XMA output reader: log pre-call args (fn id 0x825B7470) and the return value
// (separate record, fn id 0x825B7471, return value in r3 slot).
REX_EXTERN(__imp__sub_825B7470);
extern "C" REX_FUNC(sub_825B7470) {
  LogGainCall(ctx, 0x825B7470);
  __imp__sub_825B7470(ctx, base);
  LogGainCall(ctx, 0x825B7471);
}