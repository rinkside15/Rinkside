// NHL_DEV_BENCHSEED=<u32>: CPU benchmarks play the same match on every run (scripts\bench_playnow.ps1).
//
// NHL_DET_RNGSEED pins the boot seed, but the menus and the intro draw from the main RNG a
// wall-clock-dependent number of times (how fast the pad got through them), so each run
// still reaches the opening faceoff with its own RNG and gameplay seed. This re-seeds both
// at the end of every A tick that enters live play (sim_pass.h): the main RNG from the seed
// and the gameplay seed (AD+0xAC, which a faceoff's milestone restore draws from it) to the
// seed itself. Off: one load and a branch per A tick, with the probe on (it calls this).

#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/logging.h>

#include "src/netplay.h"
#include "src/online/probe.h"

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

bool g_was_live = false;  // sim thread only

}  // namespace

void nhl::dev::BenchSeedOnATick(uint8_t* base, bool live) {
  const Seed& seed = BenchSeed();
  if (!seed.on) return;
  if (live && !g_was_live) {
    nhl::netplay::ReseedRngs(seed.value);
    const uint32_t be = _byteswap_ulong(seed.value);
    std::memcpy(base + kGameplaySeed, &be, 4);
    REXLOG_INFO("[dev-bench] live play: RNG and gameplay seed set to {:08X}", seed.value);
  }
  g_was_live = live;
}
