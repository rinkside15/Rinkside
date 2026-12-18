// Online matches: the main RNG (0x83B3A88C, drawn by sub_82775F58) starts every A tick from a
// value every copy of the match shares, so what the sim draws does not depend on what else
// drew from it on this PC.
//
// The same generator is drawn by presentation code on the render thread (about 250 draw sites;
// 43 in the camera band 0x8343-0x8346, 20 in 0x834C-0x834D: the pre-faceoff cut-in picks its
// kind with one, documentation/archive/netcode-research/a5-wallclock-readers.md item 8 and a8 finding 17) and by
// B ticks whose number per A tick follows the frame rate. A copy that drew a few extra times
// before a faceoff then lines it up from different random values: prod 2026-11-09, games 2680,
// 2681, 2682 and 2709, two copies out of eight to ten part from the first sync record with one
// skater at a constant offset and identical velocities, and stay out of step until kicked
// ("blue helmets"). shared/diagnostics/dev_bench_seed.cpp showed the cure offline: re-seeding at the start of
// every A tick makes a match replay exactly.
//
// Here the seed is the match's relay port mixed with the number of A ticks since the netcode's
// StartMatch (sub_8313E798), which every copy reaches at the same record. Every copy of a match
// has to run it (a game release; mixed versions part). NHL_DET_SIMRNG=0 turns it off.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/logging.h>

#include "online/client/netplay/netplay.h"
#include "online/client/spectating/observer.h"

namespace {

const bool g_on = [] {
  if (const char* v = std::getenv("NHL_DET_SIMRNG"); v && *v) return std::strcmp(v, "0") != 0;
  const char* online = std::getenv("NHL_ONLINE");
  return online && *online && std::strcmp(online, "0") != 0;
}();

std::atomic<bool> g_armed{false};
std::atomic<bool> g_restart{false};  // StartMatch ran: the next A tick counts from 0
std::atomic<uint32_t> g_seed{0};
uint32_t g_ticks = 0;  // sim thread only

uint32_t Mix(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x;
}

}  // namespace

namespace nhl::det {

// StartMatch (online/client/spectating/observer.cpp's hook of sub_8313E798), on every copy.
void SimRngStartMatch() {
  if (!g_on) return;
  const uint16_t port = nhl::observer::RelayPort();
  g_seed.store(Mix(0x52534E47u ^ port), std::memory_order_relaxed);
  g_restart.store(true, std::memory_order_relaxed);
  g_armed.store(true, std::memory_order_release);
  REXLOG_INFO("[det] sim RNG: StartMatch (relay port {}), main RNG re-seeded every A tick", port);
}

// Start of an A tick (AI0's Module::Update, online/client/diagnostics/probe.cpp), before anything draws.
void SimRngBeforeATick() {
  if (!g_on || !g_armed.load(std::memory_order_acquire)) return;
  if (g_restart.exchange(false, std::memory_order_acq_rel)) g_ticks = 0;
  const uint32_t seed = g_seed.load(std::memory_order_relaxed);
  nhl::netplay::ReseedRngs(Mix(seed + g_ticks * 0x9E3779B9u), false);
  if (g_ticks == 0) REXLOG_INFO("[det] sim RNG: first A tick of the match");
  ++g_ticks;
}

}  // namespace nhl::det
