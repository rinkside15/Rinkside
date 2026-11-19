// NHL_DET_TICKCLOCK=1: drive the guest timer's ns stopwatch from the sim tick, so in-match
// readings of it depend on sim ticks, not on wall time (plan A5;
// docs/netcode-research/a5-wallclock-readers.md).
//
// The ns stopwatch (0x83BF9248) feeds the ScriptsManager timeline, the FE watchdog, two
// camera hold timers and srand(-1). At match load (the ScriptsManager constructor) it is
// re-based to the next multiple of 2^40 ns above its current reading and held there until
// the match's first A tick (AI0, sub_8340A670), so the load's length does not reach it.
// From that tick on it reads base + ticks since that tick x 16,666,667 ns. The clock only
// jumps forward, and from the constructor on its low 40 bits (the srand seed word
// included) are the same on every run. The ms stopwatch (0x83BF9230) stays on real time:
// frozen between ticks it would stall the 16 ms receive pump and the FE pause/quit
// timeouts.
//
// Still on wall time (open A5 items 3 and 11): the FE's own stopwatches 0x83BCE5B0 (the
// FE pump the scripts' render handshake runs) and 0x83BCE740 (Apt), and the handshake's
// Sleep(1) wait on the render thread. Per the A7 caveat, CRT rand keeps a pre-match seed
// if nothing reseeds it at match start.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "sim_pass.h"
#include "src/menu_probe.h"
#include "src/online/c1.h"
#include "src/online/probe.h"

void CamGateMatchStart();  // src/sim_camera_gate.cpp

namespace {

constexpr uint32_t kNsStopwatch = 0x83BF9248;
// The offline tick generator sub_8360C2A0 counts due ticks from this same stopwatch; fed
// the tick clock it would never see a tick fall due.
constexpr uint32_t kTickGeneratorReturn = 0x8360C2C4;
constexpr uint64_t kNsPerTick = 16666667;
constexpr uint64_t kNsPerRecord = 33333333;  // online stream record = two 60 Hz sim frames

constexpr uint64_t kBaseAlign = 1ull << 40;

std::atomic<uint64_t> g_ticks{0};
std::atomic<uint64_t> g_base_ns{0}, g_base_tick{0};
std::atomic<bool> g_active{false};
std::atomic<bool> g_held{false};  // re-based, waiting for the match's first A tick
thread_local bool g_scripts_clock_read = false;
uint32_t g_script_last_index = 0;
uint64_t g_script_index_epoch = 0;
uint64_t g_script_base_ns = 0;
uint64_t g_script_last_ns = 0;

bool ScriptClock() {
  static const bool on = [] {
    const char* online = std::getenv("NHL_ONLINE");
    const char* e = std::getenv("NHL_DET_SCRIPTCLOCK");
    const bool enabled = e && *e ? *e != '0' : (online && *online && *online != '0');
    REXLOG_INFO("[det] script clock: {}", enabled ? "on" : "off");
    return enabled;
  }();
  return on;
}

uint64_t ScriptNs() {
  uint32_t index = nhl::probe::StreamIndex();
  // Preserve forward time if the stream index restarts or an observer restores a checkpoint.
  if (index < g_script_last_index) g_script_index_epoch += uint64_t(g_script_last_index - index) + 1;
  g_script_last_index = index;
  const uint64_t candidate = g_script_base_ns + (g_script_index_epoch + index) * kNsPerRecord;
  if (candidate > g_script_last_ns) g_script_last_ns = candidate;
  static uint32_t reads = 0;
  if ((++reads % 300) == 0) REXLOG_INFO("[det] script clock read: index {}", index);
  return g_script_last_ns;
}

uint64_t VirtualNs() {
  const uint64_t base_ns = g_base_ns.load(std::memory_order_relaxed);
  if (g_held.load(std::memory_order_acquire)) return base_ns;
  return base_ns +
         (g_ticks.load(std::memory_order_relaxed) - g_base_tick.load(std::memory_order_relaxed)) * kNsPerTick;
}

bool TickClock() {
  static const bool on = [] {
    const char* e = std::getenv("NHL_DET_TICKCLOCK");
    const bool v = e && *e && *e != '0';
    if (v) REXLOG_INFO("[det] NHL_DET_TICKCLOCK on: ns stopwatch follows the sim tick");
#ifdef NHL_DET_LOG2
    REXLOG_INFO("[det] NHLLEGACY_DET_LOG2 on: vlogefp uses the deterministic log2f");
#endif
    return v;
  }();
  return on;
}

}  // namespace

// sub_828A0360: the skip check at the top of every sim tick in sub_828ADFD8 (its only caller).
REX_HOOK_RAW(sub_828A0360) {
  if (TickClock()) g_ticks.fetch_add(1, std::memory_order_relaxed);
  nhl::probe::OnSimFrame();  // one hook per guest function: the probe counts frames here
  nhl::menu_probe::Log("tick");
  nhl::c1::OnSkipCheck(ctx, base);  // faceoff checkpoints: X's first-frame inputs
  __imp__sub_828A0360(ctx, base);
}

// sub_8265CAD8(stopwatch): EA stopwatch elapsed time, in the stopwatch's units.
REX_HOOK_RAW(sub_8265CAD8) {
  const uint32_t stopwatch = ctx.r3.u32;
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_8265CAD8(ctx, base);
  if (g_scripts_clock_read && stopwatch == kNsStopwatch && ScriptClock()) {
    ctx.r3.u64 = ScriptNs();
    return;
  }
  if (stopwatch != kNsStopwatch || lr == kTickGeneratorReturn || !g_active.load(std::memory_order_acquire))
    return;
  ctx.r3.u64 = VirtualNs();
}

// sub_834D1F98(this): ScriptsManager constructor, run at match load (sub_828AD098 ->
// sub_834D22C0). Re-bases the tick clock and holds it until the first A tick.
REX_HOOK_RAW(sub_834D1F98) {
  const uint32_t scripts_manager = ctx.r3.u32;
  __imp__sub_834D1F98(ctx, base);
  CamGateMatchStart();  // the cut-in shadow starts clear (its reset no longer clears it off the sim)
  if (ScriptClock()) {
    g_script_base_ns = 0;
    const uint64_t now = ScriptNs();
    REX_STORE_U64(scripts_manager + 0x580, now);
  }
  if (!TickClock()) return;
  const uint64_t ticks = g_ticks.load(std::memory_order_relaxed);
  uint64_t cur;
  if (g_active.load(std::memory_order_acquire)) {
    cur = VirtualNs();
  } else {
    PPCContext real = ctx;  // the real reading, read the way the guest does
    real.r3.u64 = kNsStopwatch;
    real.lr = 0;
    __imp__sub_8265CAD8(real, base);
    cur = real.r3.u64;
  }
  const uint64_t rebased = (cur + kBaseAlign - 1) & ~(kBaseAlign - 1);
  g_base_ns.store(rebased, std::memory_order_relaxed);
  g_held.store(true, std::memory_order_release);
  g_active.store(true, std::memory_order_release);
  REXLOG_INFO("[det] tick clock re-based at sim tick {}: {} ns -> {} ns, held until the first A tick", ticks, cur,
              rebased);
}

// Scope the virtual stopwatch to ScriptsManager's wall-clock delta read only.
REX_HOOK_RAW(sub_834C6388) {
  const bool was_scripts_clock_read = g_scripts_clock_read;
  g_scripts_clock_read = true;
  __imp__sub_834C6388(ctx, base);
  g_scripts_clock_read = was_scripts_clock_read;
}

void OnATick() {
  if (!g_held.load(std::memory_order_acquire)) return;
  const uint64_t ticks = g_ticks.load(std::memory_order_relaxed);
  g_base_tick.store(ticks, std::memory_order_relaxed);
  g_held.store(false, std::memory_order_release);
  const uint64_t ns = g_base_ns.load(std::memory_order_relaxed);
  REXLOG_INFO("[det] tick clock runs from the first A tick (sim tick {}): {} ns, low 40 bits {:010X}", ticks, ns,
              ns & (kBaseAlign - 1));
}
