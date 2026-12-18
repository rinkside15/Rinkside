// NHL_DEV_BENCHSEED=<u32>: CPU benchmarks play the same match on every run (scriptsench_playnow.ps1).
//
// NHL_DET_RNGSEED pins the boot seed, but the menus draw from the main RNG a wall-clock-
// dependent number of times (how fast the pad got through them), and so do B ticks, whose
// count per A tick follows the frame rate. Two runs then part at the first faceoff's
// milestone restore, which draws the gameplay seed (AD+0xAC) from the main RNG. So at the
// start of every A tick (AI0) this re-seeds the main RNG from the seed and the A tick's
// number since the match's first A tick, and at the first one also sets the gameplay seed to
// the seed: what an A tick draws then depends on nothing a B tick or another thread did.
// The draws cost the same; only their values are pinned. Off: one load and a branch per A
// tick, with the probe on (it calls this).

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/logging.h>

#include "online/client/netplay/netplay.h"
#include "online/client/diagnostics/probe.h"

namespace {

constexpr uint32_t kGameplaySeed = 0x83C87508 + 0xAC;  // AD+0xAC (probe_digest.cpp)

struct Seed {
  bool on = false;
  uint32_t value = 0;
};

const Seed& BenchSeed() {
  static const Seed s = [] {
    Seed out;
    const char* e = std::getenv("NHL_DEV_BENCHSEED");
    if (!e || !*e) return out;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(e, &end, 0);
    if (end == e || *end || v > 0xFFFFFFFFull) {
      REXLOG_WARN("[dev-bench] NHL_DEV_BENCHSEED='{}' is not a valid u32; off", e);
      return out;
    }
    out.on = true;
    out.value = uint32_t(v);
    return out;
  }();
  return s;
}

std::atomic<uint32_t> g_ticks{0};  // A ticks since the first; written by the sim thread only

}  // namespace

void nhl::dev::BenchSeedBeforeATick(uint8_t* base) {
  const Seed& seed = BenchSeed();
  if (!seed.on) return;
  const uint32_t n = g_ticks.load(std::memory_order_relaxed);
  nhl::netplay::ReseedRngs(seed.value + n * 0x9E3779B9u, false);
  g_ticks.store(n + 1);
  if (n == 0) {
    const uint32_t be = _byteswap_ulong(seed.value);
    std::memcpy(base + kGameplaySeed, &be, 4);
    REXLOG_INFO("[dev-bench] first A tick: gameplay seed {:08X}, main RNG re-seeded every A tick", seed.value);
  }
}

uint32_t nhl::dev::BenchATicks() { return g_ticks.load(); }
