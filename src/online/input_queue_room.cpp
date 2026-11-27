// Online matches: a copy whose simulation falls behind keeps every received input and catches up.
//
// The QueueManager (*0x83C170AC) keeps one 'UserInputQueue' per player at QM+8+4*slot, made by
// sub_8313AA50 as a CUpdateQueue with capacity 200 (li r4,200, the constructor
// sub_8360CBC8 called at 0x8313AA94). Its message handler sub_8313E540 decodes a received input,
// updates the slot's previous record (QM+0x19C+slot*0xFC) and then, if the queue has no room
// (vfn 0x18, sub_8360B580), returns without queuing it. The merge (sub_8313EA38) only pushes into
// the OnlineControllerUpdateQueue as fast as the simulation consumes it, so on a copy running
// slowly (rig: 10-14 fps for a few seconds in PRE_FACEOFF) the per-player queues fill after
// about 200 relay ticks (6.7 s at 30 Hz) and inputs are lost on that copy only. Every later
// record then pairs the players' inputs differently from the other copies, the copy reaches
// FACEOFF on another record and splits at kickoff
// (documentation/online/desync-investigation-2026-11-25.md, "Root cause: a copy that falls
// behind drops inputs").
//
// This raises that one call's capacity to kRoom records (100 s of relay ticks). 600 was not
// enough on the rig: during STORYTELLER / PRE_FACEOFF a presentation (B) tick cost 60-90 ms with
// three copies on one PC, so a copy consumed about 10 records a second against the relay's 30
// and every copy filled 600 records at the same time. The constructor allocates
// (capacity + 1) * 0xFC bytes from heap category 29 (about 740 KB per player instead of 50 KB). Nothing else changes: a queue only holds what was received, and a copy that is not
// behind never uses the extra room. Off with NHL_INPUT_QUEUE_ROOM=0 (rig comparisons).
//
// Not done: letting a copy that is behind run more frames per pass (the OCUQ count
// sub_8313A808 caps at 10). On the rig the backlog builds while presentation (B) ticks cost
// 60-90 ms each, so throughput is CPU-bound, and 30-frame passes stalled the render at
// 0.3 fps until the rig counted the copies as down.
//
// Lockstep: every copy must consume the same records. Only the lagging copy's behaviour changes,
// from losing inputs to keeping them, which is what the other copies already did.
#include <cstdint>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_8360CBC8);

namespace {
constexpr uint32_t kUserInputQueueCall = 0x8313AA98;  // return address of sub_8313AA50's call
constexpr uint32_t kStockRoom = 200;
constexpr uint32_t kRoom = 3000;

const bool g_on = [] {
  const char* v = std::getenv("NHL_INPUT_QUEUE_ROOM");
  return !(v && v[0] == '0');
}();
}  // namespace

// sub_8360CBC8(queue, capacity, flag): the CUpdateQueue constructor.
extern "C" REX_FUNC(sub_8360CBC8) {
  if (g_on && uint32_t(ctx.lr) == kUserInputQueueCall && ctx.r4.u32 == kStockRoom) {
    const uint32_t queue = ctx.r3.u32;
    ctx.r4.u64 = kRoom;
    __imp__sub_8360CBC8(ctx, base);
    // +4 records, +8 the index array, +0x10 capacity + 1 (the constructor's allocations).
    static uint32_t logged = 0;
    if (logged++ < 12)
      REXLOG_INFO("[input-queue] player input queue {} records (stock {}): records {:08x}, indices {:08x}", kRoom,
                  kStockRoom, REX_LOAD_U32(queue + 4), REX_LOAD_U32(queue + 8));
    return;
  }
  __imp__sub_8360CBC8(ctx, base);
}

