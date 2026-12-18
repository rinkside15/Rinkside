// Online sync check: one player out of step no longer rewinds the whole lobby.
//
// The game keeps a ring of sync records per player (1280 records of 12 bytes: a tag byte,
// three more, then two big-endian 32-bit values: game state, game time). Only the checker
// copy (the player slot in the byte at 0x83D18BF1: the host) stores and compares them:
// sub_83141D38 -> sub_831417E0(manager) -> sub_83210890 -> sub_8320E8C0(ring, count, list),
// each player's record against the first player's. The others send theirs in their inputs;
// the checker keeps its own. Any difference counts a desync (sub_8313AFA8) and the checker
// resyncs: everyone rewinds to the last checkpoint (it goes out in the shared input stream),
// and the 5th (gNumDesyncsBeforeDisconnect) disconnects everyone. A lagger's game
// re-simulates the ticks it missed and does not always land on the same floats, so one
// player's lag rewound the whole lobby.
//
// With three players or more:
// - the checker never rewinds the lobby: it logs who is out of step and plays on;
// - the checker sends its own records in its inputs too, so the Team Play relay
//   (online/zamboni/ZamboniDedicated, SyncVote) has every player's and drops the player whose
//   records disagree with everyone else's: the one who lagged leaves, nobody else rewinds.
// Two players can't tell who drifted: the game's check stands.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

#include <fmt/format.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/social/chat.h"
#include "online/client/spectating/observer.h"
#include "online/client/diagnostics/probe.h"

REX_EXTERN(__imp__sub_831417E0);
REX_EXTERN(__imp__sub_8320E8C0);
REX_EXTERN(__imp__sub_8320ECA0);

namespace {

constexpr uint32_t kRecords = 1280, kRecordSize = 12;
constexpr uint32_t kReadIndex = 0x2D03C;  // ring: the record being compared is the next one
constexpr uint32_t kLocalSlot = 3444;     // manager: this copy's player slot
constexpr uint32_t kSlotRing = 76;        // manager: ring index per slot (-1 = none)
constexpr uint32_t kMaxSlots = 12;

std::atomic<uint32_t> g_manager{0};

// Where a desync line happened, so the logs of one match's copies line up: the Blaze game id,
// this copy's input record index (nhl::probe::StreamIndex) and the PC's clock (players' clocks
// were 35 s apart in prod game 7281).
std::string Where() {
  const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
  return "game id " + std::to_string(nhl::chat::GameId()) + ", record index " +
         std::to_string(nhl::probe::StreamIndex()) + ", unix ms " + std::to_string(ms);
}

}  // namespace

// sub_831417E0(manager): the per-frame sync check. Remembers the manager for the vote.
// An observer (online/client/spectating/observer.cpp) never checks: it never rewinds or counts desyncs.
extern "C" REX_FUNC(sub_831417E0) {
  if (nhl::observer::On()) return;
  g_manager.store(ctx.r3.u32);
  __imp__sub_831417E0(ctx, base);
}

// sub_8320E8C0(ring, count, list): 0 = not every player's record is in yet, 1 = they match,
// 2..4 = they differ (tag, first value, second value).
extern "C" REX_FUNC(sub_8320E8C0) {
  const uint32_t ring = ctx.r3.u32, list = ctx.r5.u32;
  const int32_t count = int32_t(ctx.r4.u32);
  __imp__sub_8320E8C0(ctx, base);
  const uint32_t result = ctx.r3.u32;
  const uint32_t manager = g_manager.load();
  static uint32_t compared = 0, differed = 0;
  if (result >= 1 && result <= 4) {
    ++compared;
    if (result >= 2) ++differed;
    // The first line proves the check runs; 100 is about 33 s of live play (one record per ~10 A ticks).
    if (compared == 1 || compared % 100 == 0)
      REXLOG_INFO("[sync-check] {} records compared, {} differed ({})", compared, differed, Where());
  }
  if (result < 2 || result > 4 || !manager || count <= 0 || count > int32_t(kMaxSlots)) return;

  const uint32_t local_slot = REX_LOAD_U32(manager + kLocalSlot);
  if (local_slot >= uint32_t(count)) return;
  const int32_t local = int32_t(REX_LOAD_U32(manager + kSlotRing + 4 * local_slot));
  if (local < 0) return;

  const uint32_t index = (REX_LOAD_U32(ring + kReadIndex) + 1) % kRecords;
  auto record = [&](int32_t player) { return ring + (uint32_t(player) * kRecords + index) * kRecordSize; };
  auto same = [&](int32_t a, int32_t b) {
    const uint32_t ra = record(a), rb = record(b);
    return REX_LOAD_U8(ra) == REX_LOAD_U8(rb) && REX_LOAD_U32(ra + 4) == REX_LOAD_U32(rb + 4) &&
           REX_LOAD_U32(ra + 8) == REX_LOAD_U32(rb + 8);
  };

  int players = 0, agree = 0;
  std::string odd, values;
  for (int32_t i = 0; i < count; ++i) {
    const int32_t player = int32_t(REX_LOAD_U32(list + 4 * uint32_t(i)));
    if (player < 0) continue;
    ++players;
    const uint32_t r = record(player);
    values += fmt::format(" {}:{:02x}/{:08x}/{}", i, REX_LOAD_U8(r), REX_LOAD_U32(r + 4), REX_LOAD_U32(r + 8));
    if (same(player, local)) {
      ++agree;
    } else {
      odd += (odd.empty() ? "" : ",") + std::to_string(i);
    }
  }

  // Once a copy drifts every record of it differs: log the first of a run only.
  static uint32_t last_index = ~0u;
  if (players < 3) {
    // Two players: the game's check stands (it counts a desync and everyone rewinds).
    if (index != (last_index + 1) % kRecords)
      REXLOG_WARN("[sync-check] record {} (tag {}, game time {}): the other copy is out of step, "
                  "the game rewinds (players tag/state/time:{}; {})", index, REX_LOAD_U8(record(local)),
                  REX_LOAD_U32(record(local) + 8), values, Where());
    last_index = index;
    return;
  }
  if (index != (last_index + 1) % kRecords)
    REXLOG_WARN("[sync-vote] record {} (tag {}): this copy (slot {}) agrees with {}/{} players, "
                "slot(s) {} differ: no rewind (the relay drops whoever is out of step) "
                "(players tag/state/time:{}; {})",
                index, REX_LOAD_U8(record(local)), local_slot, agree, players, odd, values, Where());
  last_index = index;
  ctx.r3.u64 = 1;
}

// sub_8320ECA0(queue, buffer, size): copies the records not yet sent (at most 6) after
// `size` bytes of `buffer`, flags the buffer (byte 1 |= 0x80) and returns the new size.
// sub_83142DF0, building this copy's input for the frame: a non-checker copies them into the
// input (its frame +464, size in r29); the checker into a scratch block (frame +720, size 5)
// for its own ring. Here the checker also copies them into its input. (Copying starts again
// from the last sent record on every call; sub_8320ED60 moves that on afterwards.)
extern "C" REX_FUNC(sub_8320ECA0) {
  const bool checker = ctx.r4.u32 == ctx.r1.u32 + 720 && ctx.r5.u32 == 5;
  const uint32_t queue = ctx.r3.u32;
  __imp__sub_8320ECA0(ctx, base);
  if (!checker || !g_manager.load()) return;
  const uint32_t manager = g_manager.load();
  int players = 0;
  const int32_t count = int32_t(REX_LOAD_U32(manager + 68));
  for (int32_t i = 0; i < count && i < int32_t(kMaxSlots); ++i)
    if (int32_t(REX_LOAD_U32(manager + kSlotRing + 4 * uint32_t(i))) >= 0) ++players;
  if (players < 3) return;
  PPCContext c = ctx;
  c.r3.u64 = queue;
  c.r4.u64 = ctx.r1.u32 + 464;
  c.r5.u64 = ctx.r29.u32;
  __imp__sub_8320ECA0(c, base);
  ctx.r29.u64 = c.r3.u32;
}
