// cpu_affinity.cpp - Intel hybrid (P/E-core) thread placement.
//
// On Intel 12th-gen+ "hybrid" CPUs the OS scheduler can park the recompiled
// game's heavy threads (NHL Sim / Render / JobManager workers, plus the SDK's
// own GPU-Command / VSync threads) on the low-clock Efficiency (E) cores. For a
// CPU/draw-submission-bound recomp that is a large perf cliff. This pins the
// process's DEFAULT CPU set to the Performance (P) cores so every thread — guest
// threads created through the SDK's KeSetAffinityThread mapping AND the SDK's own
// host threads — inherits the P-core preference without per-thread plumbing.
//
// Env-gated by NHL_PIN_PCORES (default ON). Set NHL_PIN_PCORES=0 (or "off"/"false")
// to disable, e.g. to A/B the effect. On non-hybrid CPUs (all AMD, pre-Alder-Lake
// Intel) every core reports the same EfficiencyClass, so this is a no-op; so is a
// hybrid chip with fewer than 8 P-core logical processors.
//
// Windows headers are confined to this TU (the widely-included nhllegacy_app.h
// deliberately avoids <windows.h>); the app calls the plain extern below.

#include <windows.h>
#include <timeapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

void rex_pin_pcores_if_hybrid();
void rex_request_timer_resolution();

namespace {

bool env_disabled() {
  const char* v = std::getenv("NHL_PIN_PCORES");
  if (!v || !*v) return false;  // unset/empty => enabled (default ON)
  return std::strcmp(v, "0") == 0 || _stricmp(v, "off") == 0 ||
         _stricmp(v, "false") == 0 || _stricmp(v, "no") == 0;
}

}  // namespace

void rex_pin_pcores_if_hybrid() {
  if (env_disabled()) {
    std::fprintf(stderr, "[nhl-affinity] disabled via NHL_PIN_PCORES\n");
    return;
  }

  const HANDLE proc = GetCurrentProcess();

  // Size the CPU-set buffer (first call with a null buffer returns the length).
  ULONG bytes = 0;
  GetSystemCpuSetInformation(nullptr, 0, &bytes, proc, 0);
  if (bytes == 0) return;  // API unavailable / no info — leave scheduling to the OS.

  std::vector<unsigned char> buf(bytes);
  if (!GetSystemCpuSetInformation(
          reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()), bytes,
          &bytes, proc, 0)) {
    return;
  }

  // Walk the variable-length records, tracking the max EfficiencyClass (P-cores
  // report the highest value) and collecting the CPU-set Ids in that class.
  BYTE max_eff = 0;
  bool multiple_classes = false;
  BYTE first_eff = 0;
  bool first_seen = false;
  std::vector<ULONG> pcore_ids;

  auto walk = [&](auto visitor) {
    ULONG off = 0;
    while (off + sizeof(SYSTEM_CPU_SET_INFORMATION) <= bytes) {
      auto* info = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data() + off);
      if (info->Size == 0) break;
      if (info->Type == CpuSetInformation) visitor(info->CpuSet);
      off += info->Size;
    }
  };

  // Pass 1: find the highest efficiency class and whether the system is hybrid.
  walk([&](const auto& cs) {
    if (!first_seen) { first_eff = cs.EfficiencyClass; first_seen = true; }
    else if (cs.EfficiencyClass != first_eff) { multiple_classes = true; }
    if (cs.EfficiencyClass > max_eff) max_eff = cs.EfficiencyClass;
  });

  if (!first_seen) return;
  if (!multiple_classes) {
    // Single efficiency class (AMD / non-hybrid Intel) — nothing to gain.
    std::fprintf(stderr, "[nhl-affinity] non-hybrid CPU; no P-core pinning\n");
    return;
  }

  // Pass 2: collect the P-core (max EfficiencyClass) CPU-set Ids.
  walk([&](const auto& cs) {
    if (cs.EfficiencyClass == max_eff) pcore_ids.push_back(cs.Id);
  });

  // Every thread of the process inherits the default set, and the sim, render, job, GPU
  // command and vblank threads all run at once: on a chip with few P-cores (2P+8E laptops)
  // pinning them to 4 logical processors costs more than the E-cores would.
  constexpr size_t kMinPinned = 8;
  if (pcore_ids.size() < kMinPinned) {
    std::fprintf(stderr,
                 "[nhl-affinity] hybrid CPU with only %zu P-core logical processors; no pinning\n",
                 pcore_ids.size());
    return;
  }

  if (SetProcessDefaultCpuSets(proc, pcore_ids.data(),
                               static_cast<ULONG>(pcore_ids.size()))) {
    std::fprintf(stderr,
                 "[nhl-affinity] hybrid CPU: pinned process default to %zu "
                 "P-cores (EfficiencyClass %u)\n",
                 pcore_ids.size(), static_cast<unsigned>(max_eff));
  } else {
    std::fprintf(stderr,
                 "[nhl-affinity] SetProcessDefaultCpuSets failed (err %lu)\n",
                 GetLastError());
  }
}

// 1 ms system timer for this process. Windows only gives a process a finer timer
// than its 15.6 ms default when that process asks (Windows 10 2004+), and the SDK
// paces with Sleep(1): the guest vblank worker (shared/performance/frame_pacing.cpp's 1000 Hz
// rate), the GPU thread's WAIT_REG_MEM wait and the timer queue. Unrequested, each
// of those sleeps lasts ~15.6 ms, so vblanks arrive in bursts and frames are
// presented unevenly. Also opts out of Windows 11 power throttling, which drops a
// background or occluded process back to the coarse timer and to EcoQoS cores.
// Held for the process lifetime. NHL_TIMER_RESOLUTION=0 skips it, for A/B.
void rex_request_timer_resolution() {
  if (const char* v = std::getenv("NHL_TIMER_RESOLUTION"); v && std::strcmp(v, "0") == 0) {
    std::fprintf(stderr, "[nhl-timer] disabled via NHL_TIMER_RESOLUTION\n");
    return;
  }
  const MMRESULT result = timeBeginPeriod(1);
  PROCESS_POWER_THROTTLING_STATE throttling = {};
  throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
                           PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  throttling.StateMask = 0;
  BOOL unthrottled = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                                           &throttling, sizeof(throttling));
  if (!unthrottled) {
    // IGNORE_TIMER_RESOLUTION is Windows 11 only; Windows 10 refuses the whole mask for it.
    throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    unthrottled = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                                        &throttling, sizeof(throttling));
  }
  std::fprintf(stderr, "[nhl-timer] 1 ms timer %s, power throttling %s\n",
               result == TIMERR_NOERROR ? "on" : "unavailable",
               unthrottled ? "off" : "unchanged");
}
