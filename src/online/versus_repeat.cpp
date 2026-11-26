// Versus and HUT on the relay: a late player's input repeats instead of freezing both games
// (NHL_VERSUS_REPEAT=1; docs/netcode-research/l5-versus-empty.md).
//
// Two-player modes (Versus 1, HUT 6) use the 2-player comm, whose query sub_825831F0 drops
// the entry kinds. On the relay a player with no input for a tick comes back as an Empty
// (kind 1, length 0) on the other copy, and as consumed-0 (kind 1, length 0) on their own
// copy; the QueueManager ignores length 0, so both merges wait for the late input. The team
// modes' multi comm (sub_83210B60) instead saves each slot's last wire bytes, opens a start
// gate once every slot has sent a real input, and from then on posts the saved bytes on
// Empty. This applies the same rules to the 2-player query. Both copies see the same kinds
// for every relay tick, so both repeat the same input on the same record.
// Peer-hosted games (no CombinedInputs: dist+0x5E0 is 0) and team modes are untouched.

#include <cstdint>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"
#include "src/online/probe.h"

REX_EXTERN(__imp__sub_825831F0);
REX_EXTERN(__imp__sub_8320F170);
REX_EXTERN(__imp__sub_828AD300);

namespace {

constexpr uint32_t kLocalIndex = 0x5D8;  // dist: this copy's index (ours)
constexpr uint32_t kCount = 0x5DC;       // dist: players in the input exchange
constexpr uint32_t kServerMode = 0x5E0;  // dist: set by the first CombinedInputs packet
constexpr uint32_t kMaxInput = 0x130;    // the caller's larger buffer (theirs; ours is 0x100)

struct Slot {
  bool latched;  // sent something other than Empty since StartMatch
  uint32_t len;
  uint8_t bytes[kMaxInput];
};

// One comm at a time, polled from one thread (sub_83210EE8); cleared at StartMatch.
bool g_on = false;
bool g_gate = false;
Slot g_slot[2];  // 0 = ours, 1 = theirs
uint32_t g_packets = 0, g_repeats[2] = {};

// Loading diagnostics also cover the stock peer-hosted path, where the relay's
// loading deadline cannot help. Host time here only controls logging.
using LoadingClock = std::chrono::steady_clock;
LoadingClock::time_point g_loading_start{}, g_loading_report{};
bool g_loading_pending = false;
uint32_t g_loading_packets = 0;
uint32_t g_loading_queries = 0;

void LoadingProgress(uint8_t* base, uint32_t dist, int32_t result,
                     uint32_t ours_len, uint32_t theirs_len) {
  if (!g_loading_pending) return;
  ++g_loading_queries;
  uint32_t ours = 0, theirs = 0;
  if (result > 0) {
    ++g_loading_packets;
    ours = REX_LOAD_U32(ours_len);
    theirs = REX_LOAD_U32(theirs_len);
  }
  const auto now = LoadingClock::now();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_loading_start).count();
  if (g_loading_queries == 1)
    REXLOG_INFO("[versus-load] first input query after {} ms: players {}, relay {}, result {}",
                elapsed, REX_LOAD_U32(dist + kCount), REX_LOAD_U32(dist + kServerMode), result);
  if (ours && theirs) {
    g_loading_pending = false;
    REXLOG_INFO("[versus-load] paired inputs after {} ms, {} packets ({} / {} bytes)",
                elapsed, g_loading_packets, ours, theirs);
  } else if (now - g_loading_report >= std::chrono::seconds(10)) {
    g_loading_report = now;
    REXLOG_WARN("[versus-load] waiting {} ms: players {}, relay {}, query {}, packets {}, lengths {} / {}, polls {}",
                elapsed, REX_LOAD_U32(dist + kCount), REX_LOAD_U32(dist + kServerMode),
                result, g_loading_packets, ours, theirs, g_loading_queries);
  }
}

// Seam: decided per match at StartMatch. Today an environment switch; later the match's Blaze
// attribute, so both copies of a game always agree.
bool RepeatWanted() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_VERSUS_REPEAT");
    return v && v[0] == '1';
  }();
  return on;
}

}  // namespace

// Native match-loading gate (loader+0x54: stage 0..27). Team Play can wait
// before the first A tick, so input-query diagnostics alone cannot identify
// the blocker. Observe each stage and report long waits without releasing it.
extern "C" REX_FUNC(sub_828AD300) {
  if (!nhl::online::InOnlineGame()) return __imp__sub_828AD300(ctx, base);
  const uint32_t loader = ctx.r3.u32;
  const uint32_t stage = REX_LOAD_U32(loader + 0x54);
  __imp__sub_828AD300(ctx, base);
  struct Progress {
    uint32_t loader = 0, stage = UINT32_MAX;
    uint64_t polls = 0;
    bool passed = false;
    LoadingClock::time_point started{}, reported{};
  };
  static thread_local Progress progress;
  const bool changed = progress.loader != loader || progress.stage != stage;
  const bool passed = (ctx.r3.u32 & 0xFF) != 0;
  // A passing gate advances at its caller; no clock read on further polls of it.
  if (!changed && passed && progress.passed) return;
  const auto now = LoadingClock::now();
  if (changed) {
    progress.loader = loader;
    progress.stage = stage;
    progress.polls = 0;
    progress.passed = false;
    progress.started = progress.reported = now;
  }
  ++progress.polls;
  if (changed || passed != progress.passed || now - progress.reported >= std::chrono::seconds(10)) {
    progress.reported = now;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - progress.started).count();
    REXLOG_INFO("[match-load] stage {} {}: {} ms, {} polls, stream index {}", stage,
                passed ? "passed" : "waiting", elapsed, progress.polls, nhl::probe::StreamIndex());
  }
  progress.passed = passed;
}

// sub_8320F170(comm): the 2-player comm's StartMatch reset (also run by the multi comm's).
extern "C" REX_FUNC(sub_8320F170) {
  g_on = RepeatWanted();
  g_gate = false;
  std::memset(g_slot, 0, sizeof g_slot);
  g_packets = g_repeats[0] = g_repeats[1] = 0;
  g_loading_start = g_loading_report = LoadingClock::now();
  g_loading_pending = true;
  g_loading_packets = 0;
  g_loading_queries = 0;
  __imp__sub_8320F170(ctx, base);
  REXLOG_INFO("[versus-load] StartMatch reset complete; waiting for the first input query");
}

// sub_825831F0(dist, ours, &ours_len, theirs, &theirs_len): reads one input packet into the
// two buffers. Returns > 0 if there was one, 0 if not, -4 unless exactly 2 players.
extern "C" REX_FUNC(sub_825831F0) {
  const uint32_t dist = ctx.r3.u32;
  const uint32_t ours_len = ctx.r5.u32, theirs_len = ctx.r7.u32;
  if (!g_on || REX_LOAD_U32(dist + kCount) != 2) {
    __imp__sub_825831F0(ctx, base);
    LoadingProgress(base, dist, int32_t(ctx.r3.u32), ours_len, theirs_len);
    return;
  }
  const uint32_t buf[2] = {ctx.r4.u32, ctx.r6.u32}, len_out[2] = {ctx.r5.u32, ctx.r7.u32};
  const uint32_t ours = REX_LOAD_U32(dist + kLocalIndex) & 1;
  const uint32_t index[2] = {ours, ours ^ 1};

  // The original's frame: kinds (bytes) at +80, buffers at +88, lengths at +96, by dist index.
  // Lengths start at 0: a slot missing from the roster (kind 5) is never written.
  const uint32_t sp = ctx.r1.u32 - 144;
  REX_STORE_U32(sp, ctx.r1.u32);
  for (int i = 0; i < 2; ++i) {
    REX_STORE_U8(sp + 80 + index[i], 0);
    REX_STORE_U32(sp + 88 + 4 * index[i], buf[i]);
    REX_STORE_U32(sp + 96 + 4 * index[i], 0);
  }
  PPCContext c = ctx;
  c.r1.u64 = sp;
  c.r3.u64 = dist;
  c.r4.u64 = sp + 80;
  c.r5.u64 = sp + 88;
  c.r6.u64 = sp + 96;
  sub_82583288(c, base);
  ctx.r3.u64 = c.r3.u64;

  uint8_t kind[2];
  uint32_t len[2];
  for (int i = 0; i < 2; ++i) {
    kind[i] = REX_LOAD_U8(sp + 80 + index[i]);
    len[i] = REX_LOAD_U32(sp + 96 + 4 * index[i]);
  }
  // The parser's own receive sets 0x5E0 on the first CombinedInputs packet, so it can only be
  // tested after the call: packet 0 must take the same rules as every later one on both copies.
  if (int32_t(c.r3.u32) > 0 && REX_LOAD_U32(dist + kServerMode)) {
    ++g_packets;
    // sub_8320EED0: the gate opens once both slots have sent anything but Empty.
    if (!g_gate) {
      for (int i = 0; i < 2; ++i) g_slot[i].latched |= kind[i] != 1;
      g_gate = g_slot[0].latched && g_slot[1].latched;
      if (g_gate) REXLOG_INFO("[versus-repeat] start gate open at input packet {}", g_packets);
    }
    for (int i = 0; i < 2; ++i) {
      Slot& s = g_slot[i];
      // Bit 8 is a flag on top of the kind (the parser masks it the same way).
      uint8_t k = kind[i] & ~8;
      if (g_gate && len[i] == 0 && (k == 2 || k == 3)) k = 1;
      if (k == 2 || k == 3) {
        s.len = len[i] <= kMaxInput ? len[i] : 0;
        std::memcpy(s.bytes, base + buf[i], s.len);
      } else if (k == 1) {
        std::memcpy(base + buf[i], s.bytes, s.len);
        len[i] = s.len;
        if (s.len) ++g_repeats[i];
      } else {
        len[i] = 0;  // kinds 4/5: player gone (stock posted an uninitialised length)
      }
      if (!g_gate) len[i] = 0;
    }
    if (g_packets % 1800 == 0)
      REXLOG_INFO("[versus-repeat] {} input packets: repeated ours {}, theirs {}", g_packets,
                  g_repeats[0], g_repeats[1]);
  }
  for (int i = 0; i < 2; ++i) REX_STORE_U32(len_out[i], len[i]);
  LoadingProgress(base, dist, int32_t(ctx.r3.u32), ours_len, theirs_len);
}
