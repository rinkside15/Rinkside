// Versus/HUT on the relay: the input send clock keeps to wall time, so a stall no longer makes
// a burst of stale inputs that runs both games at 2x and then mutes the player for seconds
// (on by default, NHL_VERSUS_PACE=0 off; documentation/archive/netcode-research/l5-post-hold-silence.md).
//
// NetGameDist sends an input when InputCheck sub_82583C78 reports a send delay of 0, the delay
// being max(0, uInpNext - now). Each accepted send adds the rate (34 ms) to uInpNext. Peer
// hosted, the send then clamps uInpNext to [now + rate/2, now + 2 rate] (0x82582B9C-0x82582BC8)
// and InputCheck holds the builder back while too many sends are unconsumed (0x82583D80). In
// server mode (dist+0x5E0, the relay) both are skipped:
// - after any stall (a PC hitch at a faceoff, a network outage) uInpNext is far behind now, so
//   every pass builds another input until the debt is paid: about 14 inputs after a 0.45 s
//   hitch, 550-650 after a 4 s outage. The relay queues them and runs catch-up rounds (both
//   games at 2x) until its queue is down to 4;
// - the send itself refuses inputs while the 64-entry send ring is full (-2 before the clock
//   update), so the builder spins and queues them on the game side;
// - every accepted input was charged 34 ms, so after a long burst uInpNext is seconds ahead
//   and the player sends nothing (the relay repeats the last input) until wall time catches up.
// Production 2026-12-15: every 2-player relay game ran 200-800 catch-up rounds, 0 in team
// games; a 3.4 s outage gave 644 (about 20 s at 2x).
//
// This hook, after the original InputCheck, for the 2-player comm (multi flag dist+0x5E4 clear)
// in server mode only:
// - G1: uInpNext more than 3 rates behind now is set to now (one input, then the normal 34 ms);
//   more than 3 rates ahead, to now + rate. Up to 3 extra inputs stay under the relay's catch-up
//   threshold (4 queued), and normal pass jitter never trips it. The relay already covered the missed slots with
//   repeats, so nothing the game simulates is lost; only fewer inputs are sent.
// - G2: while the send would be refused (ring full, or the next slot is the unsent one), the
//   delay reads 10 ("not ready", as the stock check says for a pending send), so no input is
//   built that the dist cannot take.
// Only what this copy sends changes, and the wire format does not: the relay decides what every
// copy simulates, so patched and unpatched clients can share a match. Peer-hosted games
// (0x5E0 clear) and the team modes' multi comm are untouched.

#include <cstdint>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_82583C78);

namespace {

constexpr uint32_t kSentIndex = 0x210;   // own sends handed to the link
constexpr uint32_t kSendNext = 0x214;    // next own send entry
constexpr uint32_t kRecvHead = 0x420;
constexpr uint32_t kSendOffset = 0x428;  // send entry = this + received entry (mod 64)
constexpr uint32_t kRate = 0x5A4;        // ms per input (34)
constexpr uint32_t kInpNext = 0x5B8;     // uInpNext: when the next input is due
constexpr uint32_t kServerMode = 0x5E0;  // set by the first CombinedInputs packet
constexpr uint32_t kMulti = 0x5E4;       // the team modes' multi comm
constexpr uint32_t kNotReady = 10;       // InputCheck's "a send is pending" delay
// The dist's clock: the function pointer the send and InputCheck call (lis -31783; lwz 15084).
constexpr uint32_t kNowFn = 0x83D93AEC;

bool PaceWanted() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_VERSUS_PACE");
    return !(v && v[0] == '0');
  }();
  return on;
}

uint32_t Mod64(uint32_t x) { return uint32_t((int32_t(x) % 64 + 64) % 64); }

uint32_t GuestNow(PPCContext& caller, uint8_t* base) {
  const uint32_t fn = REX_LOAD_U32(kNowFn);
  if (!fn) return 0;
  PPCContext c = caller;
  {
    PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}

// The send's two refusals (0x82582A3C-0x82582AE4, multi flag clear): the next entry is the
// oldest one the relay has not consumed (ring full), or the one not yet handed to the link.
bool SendWouldRefuse(uint8_t* base, uint32_t dist) {
  const uint32_t next = Mod64(REX_LOAD_U32(dist + kSendNext) + 1);
  const uint32_t oldest = Mod64(REX_LOAD_U32(dist + kRecvHead) + REX_LOAD_U32(dist + kSendOffset) - 1);
  return next == oldest || next == Mod64(REX_LOAD_U32(dist + kSentIndex));
}

struct Counters {
  uint32_t dist = 0;
  uint32_t behind = 0, ahead = 0, held = 0;
  int32_t worst_behind = 0;
  uint32_t logged = 0;
};
Counters g;  // InputCheck runs on the sim thread only

}  // namespace

// sub_82583C78(dist, &send_delay, &recv_count): NetGameDistInputCheck.
extern "C" REX_FUNC(sub_82583C78) {
  const uint32_t dist = ctx.r3.u32, send_delay = ctx.r4.u32;
  __imp__sub_82583C78(ctx, base);
  if (!send_delay || !PaceWanted() || !REX_LOAD_U32(dist + kServerMode) || REX_LOAD_U32(dist + kMulti))
    return;
  const uint32_t r3 = ctx.r3.u32;
  const int32_t rate = int32_t(REX_LOAD_U32(dist + kRate));
  const uint32_t delay = REX_LOAD_U32(send_delay);
  if (rate <= 0 || delay == kNotReady) return;
  if (g.dist != dist) g = Counters{dist};

  const uint32_t now = GuestNow(ctx, base);
  const uint32_t due = REX_LOAD_U32(dist + kInpNext);
  const int32_t lead = int32_t(due - now);  // < 0: behind wall time
  if (lead < -3 * rate) {
    REX_STORE_U32(dist + kInpNext, now);
    ++g.behind;
    if (-lead > g.worst_behind) g.worst_behind = -lead;
    if (g.logged < 40 && -lead >= 300) {
      ++g.logged;
      REXLOG_INFO("[versus-pace] send clock {} ms behind: {} inputs skipped (resets {}, ahead {}, held {})", -lead,
                  -lead / rate, g.behind, g.ahead, g.held);
    }
  } else if (lead > 3 * rate) {
    REX_STORE_U32(dist + kInpNext, now + uint32_t(rate));
    ++g.ahead;
    if (g.logged < 40) {
      ++g.logged;
      REXLOG_INFO("[versus-pace] send clock {} ms ahead: pulled back to one input", lead);
    }
  }
  const int32_t left = int32_t(REX_LOAD_U32(dist + kInpNext) - now);
  uint32_t out = left > 0 ? uint32_t(left) : 0;
  if (out == 0 && SendWouldRefuse(base, dist)) {
    out = kNotReady;
    if (g.held++ % 300 == 0)
      REXLOG_INFO("[versus-pace] send ring full: input held ({} times)", g.held);
  }
  if (out != delay) REX_STORE_U32(send_delay, out);
  ctx.r3.u64 = r3;
}
