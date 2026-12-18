// Menu latency and pacing probe (see menu_probe.h). Events, one per line:
//   press <bit> / release <bit>   the scripted pad (shared/diagnostics/dev_pad.cpp) changed a button
//   poll <buttons>                the guest's pad poll first returned a changed scripted state
//   tick                          a 60 Hz main-loop frame starts (sub_828A0360)
//   fe <us>                       the frontend update sub_8299B4A8 ran, for <us>
//   open <since_wait_us> <path>   the guest opened a frontend file; since_wait_us is how long
//                                 before that the opening thread's last guest wait returned
//                                 (the job's wake-up, so roughly when the job was posted)
//   close <path>                  the file was closed (the load finished)
//   ion <us>                      one ION script runtime step (30 Hz), for <us>
//   swap <n> <draws> <changed> <consts> <verts> <layout>
//                                 guest swap n reached the GPU; changed = draws whose shader
//                                 constants or vertex data differ from the previous frame's
//                                 (shared/renderer/core/nhl_vk_backend.cpp), then three frame hashes
//   present <n> <paints>          the host presented a frame showing guest swap n, after
//                                 <paints> repaints of the previous one
// The file is buffered and written every 100 ms by its own thread.

#include "shared/diagnostics/menu_probe.h"
#include "shared/input/menu_kbm.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

#include <rex/hook.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace nhl::menu_probe {

extern const bool g_on = [] {
  const char* v = std::getenv("NHL_MENU_PROBE");
  return v && *v && *v != '0';
}();

namespace {

int64_t NowUs() {
  static const int64_t freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return int64_t(f.QuadPart);
  }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return int64_t(t.QuadPart / freq * 1'000'000 + t.QuadPart % freq * 1'000'000 / freq);
}

std::mutex g_mu;
std::string g_buf;
thread_local int64_t t_wait_returned = 0;

void Flusher() {
  const char* v = std::getenv("NHL_MENU_PROBE");
  const std::string path = std::string(v) == "1" ? "menu_probe.txt" : v;
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::string out;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    {
      std::lock_guard lock(g_mu);
      out.swap(g_buf);
    }
    if (out.empty()) continue;
    std::fwrite(out.data(), 1, out.size(), f);
    std::fflush(f);
    out.clear();
  }
}

}  // namespace

void Write(const std::string& text) {
  const int64_t now = NowUs();
  static std::once_flag started;
  std::call_once(started, [] { std::thread(Flusher).detach(); });
  const std::string line = fmt::format("{} {} {}\n", now, GetCurrentThreadId(), text);
  std::lock_guard lock(g_mu);
  g_buf += line;
}

void PadSampled(uint16_t buttons) {
  static std::atomic<uint16_t> last{0};
  if (g_on && last.exchange(buttons) != buttons) Log("poll {:04x}", buttons);
}

void OnWaitReturned() {
  if (g_on) t_wait_returned = NowUs();
}

int64_t SinceWaitUs() { return t_wait_returned ? NowUs() - t_wait_returned : -1; }

}  // namespace nhl::menu_probe

// Extra frontend steps while the RinkSide menu covers the native one (menu_kbm::MenuRepeat,
// set by the overlay): the update and the ION script step run that many times per call, so
// the native menu's frame-counted waits finish sooner. Each repeat starts from the caller's
// registers; memory carries the work forward.
template <class F>
static void Repeated(PPCContext& ctx, uint8_t* base, F&& call) {
  const int n = nhl::menu_kbm::MenuRepeat();
  if (n <= 1) return call();
  const PPCContext entry = ctx;
  call();
  for (int i = 1; i < n; ++i) {
    ctx = entry;
    call();
  }
}

// The frontend update (docs: a5-wallclock-readers finding 23): runs the ION scripts' 30 Hz
// pump and advances the Apt movies.
REX_HOOK_RAW(sub_8299B4A8) {
  if (!nhl::menu_probe::g_on) return Repeated(ctx, base, [&] { __imp__sub_8299B4A8(ctx, base); });
  const auto t0 = std::chrono::steady_clock::now();
  Repeated(ctx, base, [&] { __imp__sub_8299B4A8(ctx, base); });
  nhl::menu_probe::Log(
      "fe {}", std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
}

// One step of the ION script runtime: the FE pump (sub_82996650) calls vfn +8 of the object
// at 0x83D945B4 once per 33,333 us due (0x82996840); that slot is this function.
REX_HOOK_RAW(sub_826FBD68) {
  if (!nhl::menu_probe::g_on) return Repeated(ctx, base, [&] { __imp__sub_826FBD68(ctx, base); });
  const auto t0 = std::chrono::steady_clock::now();
  Repeated(ctx, base, [&] { __imp__sub_826FBD68(ctx, base); });
  nhl::menu_probe::Log(
      "ion {}", std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
}
