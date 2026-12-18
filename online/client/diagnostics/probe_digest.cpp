// Fine digest per confirmed tick (NHL_PROBE=1; plan section 4.2, D2): one 64-bit hash plus five
// group hashes over pointer-free sim state only, so copies of one match can be compared by
// stream index without per-copy heap addresses making them differ. FNV-1a 64 over the guest
// bytes as stored (big-endian). Ranges:
//   puck:          the tPuck (*0x83C1D274) trajectory body +0x30 position and +0x50 velocity
//                  (12 B each), and the tPuck's blackboard block (tPuck+0xB0, which the
//                  physics puck reads as its AI puck: sub_8336B510) +0x10 position and +0x20
//                  velocity per tick (12 B each)
//   home skaters:  objects 0-17 of 0x83C1D318 (team 0's tSkaters, sub_834006B8): body +0x30
//                  and +0x50 (12 B each)
//   away skaters:  objects 20-37 (team 1), the same ranges
//   goalies:       objects 18, 19, 38, 39, the same ranges
//   game state:    AD 0x83C87508: +0xA8 tick (4 B), +0xAC gameplay seed 0x83C875B4 (4 B),
//                  +0x1AA clock (2 B), +0x1AC (2 B, the short in the sync value), +0x1B0
//                  period (4 B), +0x1B4 (4 B), all read as integers by the clock getters
//                  (sub_83475E08); then GameStats, both teams (*0x83C1D120, 2 x 0x754 B: the
//                  per-team game stats, read and written as int16 by the accessors at
//                  0x82C360A0-0x82C36130), except each team's u32 at +0x74C: a guest heap
//                  pointer (0xBF9Bxxxx, different in every copy of one match; E2 byte dumps).
//                  The score's own offset in it is not pinned down.
// Pointer-free: the body ranges by the layout in trajectory_body.h (the constructor and
// SetVelocity store only floats there). The tPuck block, AD fields and GameStats are argued
// from their accessors (floats or integers), not proven over every writer.
// After the groups, each row also holds the state group's parts (the raw AD fields and a
// GameStats-only hash), so a state difference can be pinned to one field, then the tick's A
// time in us and whether it was live play (sim_pass.h): not state, digest_compare skips them.
// A body whose vtable is not a trajectory's (or a null object) hashes as a 0 marker.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <process.h>
#include <mutex>
#include <string>
#include <utility>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/diagnostics/probe.h"
#include "online/client/diagnostics/trajectory_body.h"

namespace {

constexpr uint32_t kPuck = 0x83C1D274;     // u32: the tPuck
constexpr uint32_t kObjects = 0x83C1D318;  // u32[40]: the players by object index
constexpr uint32_t kAD = 0x83C87508;       // gameplay state block
constexpr uint32_t kGameStats = 0x83C1D120;
constexpr uint32_t kTeamStatsBytes = 0x754;
constexpr uint32_t kTeamStatsPointer = 0x74C;  // a heap pointer: left out of the hash
constexpr std::pair<uint32_t, uint32_t> kStateFields[] = {{0xA8, 4}, {0xAC, 4}, {0x1AA, 2}, {0x1AC, 2}, {0x1B0, 4}, {0x1B4, 4}};

struct Fnv {
  uint64_t h = 0xCBF29CE484222325ull;
  void Add(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  }
  void Add(uint64_t v) {
    for (int i = 0; i < 8; ++i) h = (h ^ uint8_t(v >> (8 * i))) * 0x100000001B3ull;
  }
};

bool Guest(uint32_t va, uint32_t size) { return va >= 0x40000000u && va < 0xFFFF0000u - size; }

std::mutex g_mutex;
nhl::probe::DigestSummary g_summary;
uint32_t g_index = ~0u, g_sub = 0;
uint32_t g_input_rows = 0;
FILE* g_file = nullptr;

}  // namespace

namespace nhl::probe {

void Digest(uint8_t* base, uint32_t stream_index, uint32_t frame, float a_ms, bool live) {
  auto bytes = [&](Fnv& f, uint32_t va, uint32_t n) {
    if (Guest(va, n)) f.Add(static_cast<const uint8_t*>(REX_RAW_ADDR(va)), n);
    else f.Add(0);
  };
  auto body = [&](Fnv& f, uint32_t object) {
    const uint32_t b = Guest(object, 0x40) ? REX_LOAD_U32(object + 0x20) : 0;
    if (!Guest(b, 0x100) || !trajectory::BodySize(REX_LOAD_U32(b))) return f.Add(0);
    bytes(f, b + trajectory::kPosition, trajectory::kVectorBytes);
    bytes(f, b + trajectory::kVelocity, trajectory::kVectorBytes);
  };
  auto player = [&](Fnv& f, uint32_t index) { body(f, REX_LOAD_U32(kObjects + 4 * index)); };

  Fnv puck, home, away, goalies, state;
  const uint32_t tpuck = REX_LOAD_U32(kPuck);
  body(puck, tpuck);
  const uint32_t block = Guest(tpuck, 0x100) ? REX_LOAD_U32(tpuck + 0xB0) : 0;
  bytes(puck, block + 0x10, 12);
  bytes(puck, block + 0x20, 12);
  for (uint32_t i = 0; i < 18; ++i) player(home, i), player(away, 20 + i);
  for (uint32_t i : {18u, 19u, 38u, 39u}) player(goalies, i);
  Fnv stats;
  for (uint32_t team = 0; team < 2; ++team) {
    const uint32_t t = REX_LOAD_U32(kGameStats) + team * kTeamStatsBytes;
    bytes(stats, t, kTeamStatsPointer);
    bytes(stats, t + kTeamStatsPointer + 4, kTeamStatsBytes - kTeamStatsPointer - 4);
  }
  for (const auto& [offset, n] : kStateFields) bytes(state, kAD + offset, n);
  state.Add(stats.h);
  uint32_t fields[std::size(kStateFields)];
  for (size_t i = 0; i < std::size(kStateFields); ++i) {
    const auto [offset, n] = kStateFields[i];
    fields[i] = n == 4 ? REX_LOAD_U32(kAD + offset) : REX_LOAD_U16(kAD + offset);
  }

  Fnv all;
  for (const Fnv* g : {&puck, &home, &away, &goalies, &state}) all.Add(g->h);

  std::lock_guard lock(g_mutex);
  // Opt-in E2E evidence: the first live records, not just their resulting state.
  // Keep this bounded and out of normal play's logging path.
  static const bool input_trace = [] {
    const char* v = std::getenv("NHL_PROBE_INPUT_TRACE");
    return v && *v && *v != '0';
  }();
  if (input_trace && live && g_input_rows++ < 64) {
    const uint32_t queue = REX_LOAD_U32(0x83C17054);  // OCUQ (same as c1_capture.cpp)
    const uint32_t inner = queue ? REX_LOAD_U32(queue + 0xC) : 0;
    const uint32_t read = inner ? REX_LOAD_U32(REX_LOAD_U32(inner + 8)) : 0;
    std::string record;
    if (inner && read != REX_LOAD_U32(inner + 0x18)) {
      const uint32_t head = REX_LOAD_U32(inner + 4) + read * 0xFC;
      for (uint32_t i = 0; i < 0xFC; ++i) record += fmt::format("{:02x}", REX_LOAD_U8(head + i));
    }
    Fnv main;
    bytes(main, 0x83B3A88C, 24);
    const auto pop = LastPopped();
    REXLOG_INFO("[probe-input] time={:08x} index={} main={:016x} popped_seq={} popped_left={} "
                "pops={} popped={:016x} record={}",
                fields[0], stream_index, main.h, pop.seq, pop.left, pop.pops, pop.hash, record);
  }
  // Two A ticks under one record (a pass that added an alignment frame) are told apart by sub.
  g_sub = stream_index == g_index ? g_sub + 1 : 0;
  g_index = stream_index;
  Fnv chain{g_summary.ticks ? g_summary.chain : Fnv{}.h};
  chain.Add(all.h);
  g_summary.chain = chain.h;
  ++g_summary.ticks;
  g_summary.last_index = stream_index;
  // One file per process, so two copies of a match can be compared.
  if (!g_file && (g_file = std::fopen(fmt::format("probe_digest_{}.csv", _getpid()).c_str(), "w")))
    std::fputs("index,sub,frame,all,puck,home,away,goalies,state,"
               "ad_a8,ad_ac,ad_1aa,ad_1ac,ad_1b0,ad_1b4,stats,a_us,live\n", g_file);
  if (!g_file) return;
  std::fprintf(g_file, "%u,%u,%u,%016llx,%016llx,%016llx,%016llx,%016llx,%016llx,%x,%x,%x,%x,%x,%x,%016llx,%u,%d\n",
               stream_index, g_sub, frame, (unsigned long long)all.h, (unsigned long long)puck.h,
               (unsigned long long)home.h, (unsigned long long)away.h, (unsigned long long)goalies.h,
               (unsigned long long)state.h, fields[0], fields[1], fields[2], fields[3], fields[4], fields[5],
               (unsigned long long)stats.h, unsigned(a_ms * 1000.0f), int(live));
  if (g_summary.ticks % 30 == 0) std::fflush(g_file);
}

DigestSummary TakeDigestSummary() {
  std::lock_guard lock(g_mutex);
  DigestSummary out = g_summary;
  g_summary = {};
  g_input_rows = 0;
  g_index = ~0u;
  if (g_file) std::fprintf(g_file, "# match end: %llu ticks\n", (unsigned long long)out.ticks), std::fflush(g_file);
  return out;
}

}  // namespace nhl::probe
