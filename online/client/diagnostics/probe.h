// Phase 0B probe build (NHL_PROBE=1; documentation/archive/netcode-plan-detail.md section 8, experiments L1b,
// R3, D2): press-to-effect latency of scripted presses, sim CPU per tick, a fine digest per
// confirmed tick, and a stats upload at match end. Off: every hook only calls through.
#pragma once

#include <cstdint>

struct PPCContext;

namespace nhl::probe {

extern const bool g_on;

// The scripted pad (shared/diagnostics/dev_pad.cpp) pressed `xinput_bit`, and the guest polled `buttons`.
void OnPress(uint16_t xinput_bit);
void OnPadSampled(uint16_t buttons);
// A frame went to the swap (VdSwap).
void OnPresent();
// One sim pass (sub_828ADFD8), timed. A guest function takes one hook: that one is
// online/client/netplay/sim_sync_jobs.cpp's, which calls this.
void SimPass(PPCContext& ctx, uint8_t* base);
// A frame of the pass is about to run (sub_828A0360, hooked in online/client/netplay/det_clock.cpp).
void OnSimFrame();

// Fine digest of the sim state after an A tick (online/client/diagnostics/probe_digest.cpp), keyed by the
// stream index; written to probe_digest_<pid>.csv with the tick's A time and live-play flag
// (tools/analysis/bench_pair.py pairs two runs' ticks by them).
struct DigestSummary {
  uint64_t ticks = 0, chain = 0;  // chain: hash over every tick's digest, in order
  uint32_t last_index = 0;
};
void Digest(uint8_t* base, uint32_t stream_index, uint32_t frame, float a_ms, bool live);
DigestSummary TakeDigestSummary();

// Records consumed this match (the digest key); 0 with the probe off.
uint32_t StreamIndex();
// A spectator that joined at a faceoff takes the players' index there (observer_join.cpp).
void SetStreamIndex(uint32_t index);

// The OCUQ record the last pop read: byte 2 (sequence), byte 3 (frames left before the pop),
// pops (every pop of the process) and, with NHL_PROBE_INPUT_TRACE only, an FNV-1a over the
// record without byte 3 (else 0). seq is -1 before the first pop.
struct LastPop {
  int seq = -1;
  uint32_t left = 0, pops = 0;
  uint64_t hash = 0;
  uint8_t bytes[0xFC] = {};  // the record, with NHL_PROBE_INPUT_TRACE only
};
LastPop LastPopped();

}  // namespace nhl::probe

namespace nhl::dev {
// Start of an A tick with the probe on (shared/diagnostics/dev_bench_seed.cpp, NHL_DEV_BENCHSEED).
void BenchSeedBeforeATick(uint8_t* base);
// A ticks started since the match's first, with NHL_DEV_BENCHSEED on (else 0).
uint32_t BenchATicks();
}  // namespace nhl::dev
