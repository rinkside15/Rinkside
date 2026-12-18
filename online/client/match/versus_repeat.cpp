// Peer input receive: bounds on what the other copy's packets can make this copy write, in
// every online match, and for Versus and HUT on the relay a late player's input that repeats
// instead of freezing both games (on by default, NHL_VERSUS_REPEAT=0 off; documentation/archive/netcode-research/l5-versus-empty.md).
//
// Bounds (honest copies never trip them; a modified or broken peer did, and crashed this copy):
// - the 2-player query sub_825831F0 parses one queued packet into the caller's two 256-byte
//   stack buffers (sub_83210EE8 r1+128 and r1+384, saved registers from r1+640). The other
//   player's input is the rest of the packet (up to about 1211 bytes on the OSDK's 1200-byte
//   link), and a packet shorter than its own header makes that length negative (a 4 GB copy).
//   On the relay a packet's first byte also picks which of our own sends is "ours"; an unsent
//   one has size 0 (again 4 GB). A slot marked kind 5 leaves its length unwritten. The hook
//   runs the parser on a frame of its own with both lengths zeroed, and a packet that would
//   copy more than 256 bytes into either buffer posts that input empty, with a log line.
// - the input decoder sub_831454F8 copies a raw tail of len - consumed bytes to out + wire[0].
// - CommUDP's receive sub_82598B60 copies a packet into a fixed-width ring slot.
//
// Repeat: two-player modes (Versus 1, HUT 6) use the 2-player comm, whose query sub_825831F0
// drops the entry kinds. On the relay a player with no input for a tick comes back as an Empty
// (kind 1, length 0) on the other copy, and as consumed-0 (kind 1, length 0) on their own copy;
// the QueueManager ignores length 0, so both merges wait for the late input. The team modes'
// multi comm (sub_83210B60) instead saves each slot's last wire bytes, opens a start gate once
// every slot has sent a real input, and from then on posts the saved bytes on Empty. This
// applies the same rules to the 2-player query. Both copies see the same kinds for every relay
// tick, so both repeat the same input on the same record. Peer-hosted games (no CombinedInputs:
// dist+0x5E0 is 0) and team modes are untouched.

#include <atomic>
#include <bit>
#include <cstdint>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/network/online.h"
#include "online/client/diagnostics/probe.h"

REX_EXTERN(__imp__sub_825831F0);
REX_EXTERN(__imp__sub_8320F170);
REX_EXTERN(__imp__sub_831454F8);
REX_EXTERN(__imp__sub_82598B60);
REX_EXTERN(__imp__sub_828AD300);

namespace {

// dist (NetGameDist). Received packets: a 64-entry ring, entry i = u32 offset into the buffer
// at u32[dist+0x218] (at 0x220 + 8i) and u16 size (at 0x224 + 8i, link bytes + the link kind
// byte, which is last). Own sends: entry i = u32 offset into u32[dist+8] (at 0x10 + 8i) and u16
// size (at 0x14 + 8i, a kind byte + the input).
constexpr uint32_t kSendNext = 0x214;    // next send entry
constexpr uint32_t kRecvBuffer = 0x218;
constexpr uint32_t kRecvEntry = 0x220;
constexpr uint32_t kSendEntry = 0x10;
constexpr uint32_t kRecvHead = 0x420;    // next packet to read
constexpr uint32_t kRecvTail = 0x424;
constexpr uint32_t kSendOffset = 0x428;  // send entry = this + received entry (mod 64)
constexpr uint32_t kLocalIndex = 0x5D8;  // this copy's index (ours)
constexpr uint32_t kCount = 0x5DC;       // players in the input exchange
constexpr uint32_t kServerMode = 0x5E0;  // set by the first CombinedInputs packet
constexpr uint32_t kMasked = 0x1A8F;     // u8: a roster mask packet (kind 11) arrived
constexpr uint32_t kMaskPlayers = 0x1B18;  // u8 at + 8 x mask: that mask's player count
constexpr uint32_t kMaxInput = 0x100;    // each of the caller's buffers (ours and theirs)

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

// Seam: decided per match at StartMatch. On by default (servers put Versus/HUT on the relay,
// VersusOnGameServer); NHL_VERSUS_REPEAT=0 turns it off. Later the match's Blaze
// attribute, so both copies of a game always agree.
bool RepeatWanted() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_VERSUS_REPEAT");
    return !(v && v[0] == '0');  // on unless NHL_VERSUS_REPEAT=0
  }();
  return on;
}

// The ring index arithmetic of NetGameDist (srawi/addze/rlwinm/subf, then +64, twice).
uint32_t Mod64(uint32_t x) { return uint32_t((int32_t(x) % 64 + 64) % 64); }

// Bytes before the other player's input in a received packet of `size` bytes at `data`, as
// sub_82583288 computes them (0x825833A0-0x825834B8): the mask nibble and consumed-count bytes
// when present, the kind nibbles, and on the relay one length (two after a kind-10 packet) per
// player past two.
uint32_t HeaderBytes(uint8_t* base, uint32_t dist, uint32_t data, uint32_t size) {
  const uint32_t masked = REX_LOAD_U8(dist + kMasked) != 0;
  if (!REX_LOAD_U32(dist + kServerMode)) return masked + 1;
  uint32_t players = REX_LOAD_U32(dist + kCount) & 0xFFFF;
  if (masked) players = REX_LOAD_U8(dist + kMaskPlayers + 8 * (REX_LOAD_U8(data + 1) & 0xF));
  if (players == 1) players = 2;
  const uint32_t width = REX_LOAD_U8(data + size - 1) == 10 ? 2 : 1;
  return (masked + 1 + (players >> 1) + (players - 2) * width) & 0xFF;
}

// Input bytes sub_831454F8 reads before the raw tail: a 7-byte header, a 1- or 5-byte block
// (sub_8360C9E0), then a record per bit of the 12-bit mask at wire+5 (sub_8360BE98: a flag
// byte, 2 more for flag bit 0 and 1 for each of bits 1-6).
uint32_t DecodedHead(uint8_t* base, uint32_t wire) {
  uint32_t used = 7 + (REX_LOAD_U8(wire + 7) == 1 ? 5 : 1);
  const uint32_t mask = REX_LOAD_U16(wire + 5);
  for (uint32_t k = 0; k < 12; ++k) {
    if (!(mask >> k & 1)) continue;
    const uint32_t flags = REX_LOAD_U8(wire + used);
    used += 1 + (flags & 1 ? 2 : 0) + uint32_t(std::popcount(flags & 0x7Eu));
  }
  return used;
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
  const uint32_t len_out[2] = {ctx.r5.u32, ctx.r7.u32};
  if (REX_LOAD_U32(dist + kCount) != 2) {
    __imp__sub_825831F0(ctx, base);
    LoadingProgress(base, dist, int32_t(ctx.r3.u32), len_out[0], len_out[1]);
    return;
  }
  const uint32_t buf[2] = {ctx.r4.u32, ctx.r6.u32};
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
    REX_STORE_U32(len_out[i], 0);
  }
  PPCContext c = ctx;
  c.r1.u64 = sp;
  c.r3.u64 = dist;

  // The parser receives from the link only into an empty ring (0x825832C8-0x82583304). Doing
  // that here, on the same test, lets the check below see the packet it will read; a ring
  // still empty returns 0 as the parser would, without polling the link a second time.
  if (REX_LOAD_U32(dist + kRecvHead) == REX_LOAD_U32(dist + kRecvTail)) {
    const uint32_t send = Mod64(REX_LOAD_U32(dist + kSendOffset) + REX_LOAD_U32(dist + kRecvHead));
    if (send != REX_LOAD_U32(dist + kSendNext)) {
      PPCContext r = c;
      sub_825844A0(r, base);
    }
    if (REX_LOAD_U32(dist + kRecvHead) == REX_LOAD_U32(dist + kRecvTail)) {
      ctx.r3.u64 = 0;
      LoadingProgress(base, dist, 0, len_out[0], len_out[1]);
      return;
    }
  }

  // An input that would not fit its 256-byte buffer is made empty before the parser copies it,
  // since a scratch buffer cannot hold the negative (4 GB) lengths: a packet is parsed with its
  // size set to 256, so whatever header the parser reads the other player's copy stays under
  // 256 bytes; an own send without a valid size is parsed as size 1 (no bytes). Both sizes are
  // put back after.
  const uint32_t head = REX_LOAD_U32(dist + kRecvHead);
  const uint32_t data = REX_LOAD_U32(dist + kRecvBuffer) + REX_LOAD_U32(dist + kRecvEntry + 8 * head);
  const uint32_t size_at = dist + kRecvEntry + 4 + 8 * head;
  const uint16_t size = REX_LOAD_U16(size_at);
  const int32_t theirs_len = int32_t(size) - 1 - int32_t(HeaderBytes(base, dist, data, size));
  const bool bad_theirs = theirs_len < 0 || theirs_len > int32_t(kMaxInput);
  // Ours is the last of the own sends the packet answers: one, or on the relay its first byte.
  uint32_t mine_at = 0;
  uint16_t mine = 0;
  if (const uint32_t answered = REX_LOAD_U32(dist + kServerMode) ? REX_LOAD_U8(data) : 1) {
    mine_at = dist + kSendEntry + 4 + 8 * Mod64(REX_LOAD_U32(dist + kSendOffset) + answered - 1 + head);
    mine = REX_LOAD_U16(mine_at);
  }
  const bool bad_ours = mine_at && mine - 1u > kMaxInput;  // size 0 wraps
  if (bad_theirs) REX_STORE_U16(size_at, 256);
  if (bad_ours) REX_STORE_U16(mine_at, 1);
  c.r4.u64 = sp + 80;
  c.r5.u64 = sp + 88;
  c.r6.u64 = sp + 96;
  sub_82583288(c, base);
  if (bad_theirs) REX_STORE_U16(size_at, size);
  if (bad_ours) REX_STORE_U16(mine_at, mine);
  ctx.r3.u64 = c.r3.u64;

  uint8_t kind[2];
  uint32_t len[2];
  for (int i = 0; i < 2; ++i) {
    kind[i] = REX_LOAD_U8(sp + 80 + index[i]);
    len[i] = REX_LOAD_U32(sp + 96 + 4 * index[i]);
  }
  if (int32_t(c.r3.u32) > 0 && (bad_theirs || bad_ours)) {
    if (bad_theirs) len[1] = 0;
    static int logged = 0;
    if (logged++ < 20)
      REXLOG_WARN("[versus-input] malformed packet ({} bytes, other input {}, own send size {}): {} posted empty", size,
                  theirs_len, mine, bad_theirs && bad_ours ? "both" : bad_theirs ? "theirs" : "ours");
  }
  // The parser's own receive sets 0x5E0 on the first CombinedInputs packet, so it can only be
  // tested after the call: packet 0 must take the same rules as every later one on both copies.
  if (g_on && int32_t(c.r3.u32) > 0 && REX_LOAD_U32(dist + kServerMode)) {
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
        len[i] = 0;  // kinds 4/5: player gone
      }
      if (!g_gate) len[i] = 0;
    }
    if (g_packets % 1800 == 0)
      REXLOG_INFO("[versus-repeat] {} input packets: repeated ours {}, theirs {}", g_packets,
                  g_repeats[0], g_repeats[1]);
  }
  for (int i = 0; i < 2; ++i) REX_STORE_U32(len_out[i], len[i]);
  LoadingProgress(base, dist, int32_t(ctx.r3.u32), len_out[0], len_out[1]);
}

// sub_831454F8(out, wire, len): decodes one input into a 256-byte block (sub_8313E540's r1+96,
// followed by a second block and its saved registers; the observer feeder's) and returns its
// size. An input flagged wire[2] & 0x80 ends in a raw tail of len - consumed bytes, copied to
// out + wire[0] with no check: past the block when long, about 4 GB when the input is shorter
// than its records. Honest inputs decode to 252 bytes at most (sub_8320ECA0 stops adding at 240).
// Such a tail is dropped: the input decodes with len = consumed.
extern "C" REX_FUNC(sub_831454F8) {
  const uint32_t wire = ctx.r4.u32, len = ctx.r5.u32;
  if (REX_LOAD_U8(wire + 2) & 0x80) {
    const uint32_t used = DecodedHead(base, wire);
    if (used > len || REX_LOAD_U8(wire) + (len - used) > kMaxInput) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 20)
        REXLOG_WARN("[input] {}-byte input, {} bytes before its tail at {}: tail dropped", len, used,
                    REX_LOAD_U8(wire));
      ctx.r5.u64 = used;
    }
  }
  __imp__sub_831454F8(ctx, base);
}

// sub_82598B60(comm, packet, data): CommUDP stores a received packet's u32[packet] data bytes at
// slot + 20 of its comm+0xB4-byte ring slot with no check. Senders refuse more than width - 20
// (sub_8259A0D8, the same width at comm+0xD8); a longer packet is ignored like an old one (0).
extern "C" REX_FUNC(sub_82598B60) {
  const uint32_t len = REX_LOAD_U32(ctx.r4.u32), room = REX_LOAD_U32(ctx.r3.u32 + 0xB4) - 20;
  if (len > room) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 20) REXLOG_WARN("[commudp] {}-byte packet for a {}-byte slot dropped", len, room);
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_82598B60(ctx, base);
}
