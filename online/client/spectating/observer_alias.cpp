// Full lobbies (A2-12; a1-a2-observer-role finding 9): with 12 players there is no free local
// index, so the observer's preset writes gd+0xA4 = 12 (observer.cpp, sub_83214580): local slot
// 11, an alias of player 12's. Index 13 would make SetLocalSlot write past NhlLocal's 12-entry
// flag block (a1 finding 5). Blaze gives such an observer mSlotId 12 (ObserverAliasSlot), so
// its own ConnApi entry stays out of the multi comm's 12-entry table.
//
// The aim: every "is it mine" test answers as on an observer with a free index, where nothing
// is ever the observer's own. The aliased index reaches the game three ways:
// - gd+0xA4 in the type-2 receiver sub_832122C8, which turns lineup codes stamped with this
//   copy's index into local codes. Kept remote, player 12's controllers never use the local
//   controller blocks 0-7 (0x8360D5CC), get no local-controller setup in setup state 7
//   (sub_83212A88), fire no local stoppage-skip actions (sub_83514A18, sub_8351CAD0), and the
//   owner tests that map a local code to gd+0xA4 - 1 (sub_83141970, sub_831423E0,
//   sub_83514A18) never see one.
// - gd+0xA4 in CreatedPlayer apply sub_832170E0 (EASHL club setup), which skips the record whose
//   slot field equals it as "mine", and in the drop handler sub_831423E0, whose own-slot
//   branches (0x83142550, 0x83142638, sub_8311BD60) would treat player 12's drop as this
//   copy's. Both run with gd+0xA4 = 13, which no record or slot carries, then get it back.
// - the local slot byte 0x83D18BF1 in "own flag" tests: sub_8360C910(NIS + 0x14, slot, mask)
//   at the call sites listed below. They answer 0, as a free index's never-filled entry does,
//   except the FE's 0x4 tests, which answer as on any spectator (sub_8360C910 below).
// The own-flag writers (sub_8360D630, sub_8360E4D8) are already off: observer.cpp clears the
// slot's valid byte after SetLocalSlot.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/spectating/observer_modes.h"
#include "online/client/network/online.h"

REX_EXTERN(__imp__sub_832122C8);
REX_EXTERN(__imp__sub_832170E0);
REX_EXTERN(__imp__sub_831423E0);
REX_EXTERN(__imp__sub_8360C910);

namespace {

constexpr uint32_t kGameData = 0x83BFE99C;  // u32: gd
constexpr uint32_t kLocalIndex = 0xA4;      // gd: 1-based local index
constexpr uint32_t kFreeIndex = 13;         // the index a 13th player would hold: nothing carries it
constexpr uint32_t kNis = 0x83D18BE8;       // u32: NHLInputSystem (+0x14: 12 x {u32 flags, u8 valid})
constexpr uint32_t kLocalSlot = 0x83D18BF1;  // u8

// Return addresses of every sub_8360C910 call whose slot argument is the local slot byte, so
// the call asks "does my own entry carry this flag" (found by scanning generated/default: r4
// loaded from 0x83D18BF1 just before the call). 0x8330CA20 is the presentation skip check
// sub_8330C9B0 (a1 finding 9); 0x82F768C8 and 0x83119E9C the two 0x40 tests a1 left untraced;
// the 0x829A-0x829F sites are the pause and in-game menu front end. Sorted.
constexpr std::array<uint32_t, 29> kOwnFlagTests = {
    0x829A7480, 0x829AE330, 0x829EDBFC, 0x829EDC7C, 0x829EDD44, 0x829EE054, 0x829EE928, 0x829EED68,
    0x829EEEE4, 0x829EEFFC, 0x829EF078, 0x829EF1D0, 0x829EF388, 0x829EFC38, 0x829EFC88, 0x829EFCD0,
    0x829EFCF8, 0x829EFE2C, 0x829EFFD4, 0x829F0188, 0x829F02BC, 0x829F0410, 0x829F0478, 0x829F07EC,
    0x829F086C, 0x829F13C4, 0x82F768C8, 0x83119E9C, 0x8330CA20,
};

std::atomic<bool> g_aliased{false};

bool Aliased() { return g_aliased.load(std::memory_order_relaxed) && nhl::observer::On(); }

// Runs `call` while gd+0xA4 holds the free index.
template <class F>
void WithFreeIndex(uint8_t* base, uint32_t gd, F&& call) {
  const uint32_t index = REX_LOAD_U32(gd + kLocalIndex);
  REX_STORE_U32(gd + kLocalIndex, kFreeIndex);
  call();
  REX_STORE_U32(gd + kLocalIndex, index);
}

}  // namespace

namespace nhl::observer {

void SetAliased(bool on) {
  if (g_aliased.exchange(on) != on && on)
    REXLOG_INFO("[observer] full lobby: index 12 aliases player 12's, who stays remote on this copy");
}

}  // namespace nhl::observer

// Type-2 receiver (r3 GameInterfaceOnline, whose +8 is gd; r4 message, r5 sender slot).
extern "C" REX_FUNC(sub_832122C8) {
  nhl::online::LogLineupChange(base, "before exchange");
  if (!Aliased()) __imp__sub_832122C8(ctx, base);
  else WithFreeIndex(base, REX_LOAD_U32(ctx.r3.u32 + 8), [&] { __imp__sub_832122C8(ctx, base); });
  nhl::online::LogLineupChange(base, "after exchange");
}

// CreatedPlayer apply (EASHL club setup): reads gd+0xA4 once, at 0x83217174.
extern "C" REX_FUNC(sub_832170E0) {
  const uint32_t gd = REX_LOAD_U32(kGameData);
  nhl::online::LogLineupChange(base, "before CreatedPlayer apply");
  if (!Aliased() || !gd) __imp__sub_832170E0(ctx, base);
  else WithFreeIndex(base, gd, [&] { __imp__sub_832170E0(ctx, base); });
  nhl::online::LogLineupChange(base, "after CreatedPlayer apply");
}

// Drop handler (r3 QueueManager, r4 dropped slot).
extern "C" REX_FUNC(sub_831423E0) {
  const uint32_t gd = REX_LOAD_U32(kGameData);
  if (!Aliased() || !gd) return __imp__sub_831423E0(ctx, base);
  WithFreeIndex(base, gd, [&] { __imp__sub_831423E0(ctx, base); });
}

// Flag test (r3 flag block, r4 slot, r5 mask): true if the slot's flags carry the mask.
extern "C" REX_FUNC(sub_8360C910) {
  if (nhl::observer::On() && ctx.r4.u32 == REX_LOAD_U8(kLocalSlot) && ctx.r3.u32 == REX_LOAD_U32(kNis) + 0x14 &&
      std::binary_search(kOwnFlagTests.begin(), kOwnFlagTests.end(), uint32_t(ctx.lr))) {
    // The FE leaves an intermission or a pause (sub-state 3) only once its own entry shows 0x4
    // and then every valid one does (sub_829EF0F8: 0x829EF1CC, 0x829EF1FC, then game+0x30 = the
    // saved sub-state at 0x829EF2A4). A spectator's own entry never shows it, so its copy stayed
    // paused while the players resumed (run pd-2: game+0x2C 3 from record 2100 until the forced
    // join at 2999; the players resumed at 2993). Its own 0x4 is everyone's: it resumes on the
    // record the players' copies do.
    if (ctx.r5.u32 == 4) {
      PPCContext c = ctx;
      c.r4.u64 = 4;
      sub_8360DAD8(c, base);  // every valid entry shows it (a leaf: no frame needed)
      ctx.r3.u64 = c.r3.u64;
      return;
    }
    if (Aliased()) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_8360C910(ctx, base);
}
