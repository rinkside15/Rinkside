// Presentation barriers: every copy of an online team game leaves STORYTELLER and PRE_FACEOFF
// on the same record.
//
// Between plays SITCOM goes STORYTELLER (state 0xA: the period-end and pre-game stories) ->
// PRE_FACEOFF (1) -> SYNCHING (2) -> FACEOFF (3). STORYTELLER's update sub_83328930 and
// PRE_FACEOFF's update sub_8330D278 move on only once sub_834D52F8 (calls returning to
// 0x833289DC and 0x8330D298) says the presentation scripts are done, and that answer is each
// copy's own: script completion and the animation streaming behind it run on per-copy timing.
// The game's own barrier (SYNCHING, flag 0x10) comes only at the faceoff, so until then copies
// ran different states. In a 3-copy rig they left STORYTELLER on records 219, 220 and 222 for a
// faceoff at 225, left PRE_FACEOFF on 5792 and 5833 for a faceoff at 5836, and the sim state
// (positions, AD+0xA8, the gameplay seed AD+0xAC) differed between those records. With idle pads
// the faceoff restore brought them back; a player's input in those records reached different
// states on different copies.
//
// Each copy now tells the others through its own flag word in the shared input stream
// (NhlLocal *0x83D18BEC +0x1C0 + 8 x slot, the word the game's own SYNCHING 0x10 travels in): a
// gate's In bit while it is in that state, its Busy bit while its own presentation is not done.
// The readiness the state consumes is replaced by what the record being simulated shows (the
// staged flags, NHLInputSystem *0x83D18BE8 +0x14): everyone naturally done or everyone voted skip.
// Every copy reads the same record, its own entry included, so all leave on the same record. A
// gate's two bits travel in the same word, so a slot's readiness and vote arrive together,
// and each gate has its own pair so STORYTELLER's bits cannot open PRE_FACEOFF early.
//
// Bits 0x10000000-0x80000000: no constant passed to the flag functions 0x8360D068-0x8360EFA0
// sets, clears or tests them (a census of the constant call sites; a few sites pass computed
// masks, and whole-word readers were not all traced). That they reach every copy's staged flags
// is shown by the rig (scripts/three_humans.ps1, "[story-barrier] ... all in at"), not by static
// reading. kFallbackRecords after every slot showed In a gate opens anyway, so one copy whose
// presentation never finishes cannot hold the lobby; 60 s of SITCOM age is the last resort if a
// slot never shows In (that copy is out of step already).
//
// A player's skip request publishes Busy without In as a latched vote. The native skip
// predicate is held false until every valid staged slot votes, so everyone keeps watching
// until a unanimous skip or natural completion. Votes never start the straggler cut.
//
// The original sub_834D52F8 still runs every time (skip votes, force-advance). A spectator
// (observer) publishes nothing (it has no slot) and decides from the stream like the players.
// On in online team games (nhl::online::TeamPlayGame()); NHL_STORY_BARRIER=0 off, =1 forces on.
// Every copy in a match must run it.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fmt/format.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/observer.h"
#include "src/online/online.h"
#include "src/online/probe.h"

REX_EXTERN(__imp__sub_834D52F8);
REX_EXTERN(__imp__sub_8330C9B0);
REX_EXTERN(__imp__sub_8330D000);
REX_EXTERN(__imp__sub_8360DAD8);

namespace {

constexpr uint32_t kInputSystem = 0x83D18BE8;  // u32: NHLInputSystem (+0x14 staged flags)
constexpr uint32_t kNhlLocal = 0x83D18BEC;     // u32: NhlLocal (+0x1C0 + 8 x slot: own flag word)
constexpr uint32_t kLocalSlot = 0x83D18BF1;    // u8
constexpr uint32_t kSitcom = 0x83C1D220;       // SitcomData: +0 state, +0x1C age (A ticks)
constexpr int64_t kFallbackRecords = 900;      // stream records (33.3 ms each): 30 s
// Once every slot shows In and at least one shows its presentation done, the others get this long
// before the gate opens anyway (3 s). Waiting for the slowest copy left the faster copies on a frozen
// last frame that then jumped to the faceoff: prod logs 2026-11-10..20 had STORYTELLER waits over
// 5 s in 15 of 97 visits (up to 23.5 s) and PRE_FACEOFF waits up to 7.5 s.
// NHL_STORY_STRAGGLER=<records> changes it (0: wait for every copy, as before). Every copy in a match
// must use the same value.
const int64_t kStragglerRecords = [] {
  const char* v = std::getenv("NHL_STORY_STRAGGLER");
  return v && *v ? int64_t(std::strtoll(v, nullptr, 10)) : int64_t(90);
}();

struct Gate {
  const char* name;
  uint32_t state;       // SITCOM state
  uint32_t ready_call;  // the state update's call to sub_834D52F8 (bl + 4)
  uint32_t in, busy;    // this gate's bits in the flag word
  // One visit, for its log line and the fallback.
  bool logged = false, skipped = false;
  int64_t local_ready_at = -1, all_in_at = -1, first_ready_at = -1;
};

Gate g_gates[] = {
    {"STORYTELLER", 0xA, 0x833289DC, 0x10000000, 0x20000000},  // sub_83328930
    {"PRE_FACEOFF", 0x1, 0x8330D298, 0x40000000, 0x80000000},  // sub_8330D278
};

// Only the readiness call inside a gated state changes the native skip predicate.
thread_local Gate* g_skip_gate = nullptr;
bool g_sync_members_seen = false, g_sync_wait_logged = false;
uint32_t g_sync_members = 0;

bool On() {
  static const int forced = [] {
    const char* v = std::getenv("NHL_STORY_BARRIER");
    if (!v || !*v) return -1;
    return std::strcmp(v, "0") == 0 ? 0 : 1;
  }();
  if (forced >= 0) return forced == 1;
  return nhl::online::TeamPlayGame();
}

// This copy's own flag word (the game's flag setter sub_8360D630 writes only a valid entry).
uint32_t OwnWord(uint8_t* base) {
  const uint32_t local = REX_LOAD_U32(kNhlLocal);
  if (!local) return 0;
  const uint32_t entry = local + 0x1C0 + 8 * uint32_t(REX_LOAD_U8(kLocalSlot));
  return REX_LOAD_U8(entry + 4) ? entry : 0;
}

// In: naturally done; In | Busy: watching; Busy alone: skip vote (keeps watching).
void Publish(uint8_t* base, const Gate& g, bool in, bool busy, bool skipped = false) {
  if (nhl::observer::On()) return;
  const uint32_t word = OwnWord(base);
  if (!word) return;
  const uint32_t old = REX_LOAD_U32(word);
  uint32_t v = old & ~(g.in | g.busy);
  if (in) v |= skipped ? g.busy : g.in | (busy ? g.busy : 0);
  if (v != old) REX_STORE_U32(word, v);
}

struct Staged {
  bool all_in = false, any_busy = false, any_ready = false;  // any_ready: a slot In and not Busy
  bool all_skipped = false;
  uint32_t busy_mask = 0, skipped_mask = 0;
};

Staged ReadStaged(uint8_t* base, const Gate& g) {
  Staged s;
  const uint32_t input = REX_LOAD_U32(kInputSystem);
  if (!input) return s;
  bool any = false, all = true, all_skipped = true;
  for (uint32_t i = 0; i < 12; ++i) {
    const uint32_t entry = input + 0x14 + 8 * i;
    if (!REX_LOAD_U8(entry + 4)) continue;
    any = true;
    const uint32_t flags = REX_LOAD_U32(entry);
    const bool in = flags & g.in, busy = flags & g.busy;
    if (in || !busy) all_skipped = false;
    if (!in && !busy) {
      all = false;
    } else if (!in) {
      s.skipped_mask |= 1u << i;
      s.any_busy = true;  // a vote keeps watching until everyone votes
      s.busy_mask |= 1u << i;
    } else if (busy) {
      s.any_busy = true;
      s.busy_mask |= 1u << i;
    } else {
      s.any_ready = true;
    }
  }
  s.all_in = any && all;
  s.all_skipped = any && all_skipped;
  return s;
}

// Out of the gate's state: its bits off, the next visit starts over.
void Leave(uint8_t* base, Gate& g) {
  Publish(base, g, false, false);
  g.logged = g.skipped = false;
  g.local_ready_at = g.all_in_at = g.first_ready_at = -1;
}

}  // namespace

// sub_82E268C0(game): the sub-state latch at each A tick's start (game vfn 0x14). It applies the
// requested sub-state game+0x30 to the current one game+0x2C. A presentation script's end writes
// the request game+0x30 = game+0x38 (the resume value, 1: physics steps) on its own copy's timing
// (sub_834D2630, 0x834D288C), so inside a gated state one copy started skating a few records
// before the others (rig: PRE_FACEOFF ready on records 5988, 5997 and 6000, gate open at 6003).
// While SITCOM is in a gated state, a change away from sub-state 2 (scripts) other than the
// pause (3) is held: the request stays in game+0x30 and the latch applies it on the first A tick
// after the gated states are left, which is the same tick on every copy.
REX_EXTERN(__imp__sub_82E268C0);

namespace {
bool g_holding = false;
uint32_t g_held_from = 0;
}  // namespace

// Netcode StartMatch (src/online/observer.cpp, every copy, before the pre-game story): every
// gate and the hold start over. A match ends inside a gated state (the end-of-game story is
// STORYTELLER; a quit or abort can come in either) without the state's exit running, and the next
// match's pre-game story is STORYTELLER again, so nothing cleared the last visit: a prod log
// (2026-11-23) showed a 6v6 pre-game STORYTELLER "all in at 21754", the record of the 3v3 game's
// end story before it. Only copies that had played an earlier match carried such records, so their
// straggler cut and fallbacks fired on other records than a fresh copy's and the copies left the
// pre-game story apart (waits up to 60 s, a match lost 14 s after the opening faceoff) until
// everyone restarted the game.
void StoryBarrierMatchStart(uint8_t* base) {
  for (Gate& g : g_gates) Leave(base, g);
  g_holding = false;
  g_held_from = 0;
  g_sync_members_seen = g_sync_wait_logged = false;
  g_sync_members = 0;
}

// SYNCHING entry publishes native 0x200. Readiness 0x10 is also used by other
// barriers, so seeing it alone does not identify this SYNCHING visit.
extern "C" REX_FUNC(sub_8330D000) {
  g_sync_members_seen = g_sync_wait_logged = false;
  g_sync_members = 0;
  __imp__sub_8330D000(ctx, base);
}

extern "C" REX_FUNC(sub_8360DAD8) {
  // Only sub_8330D2C8's all-ready query changes; frame skipping and all other
  // callers retain the original result. Spectators use their checkpoint path.
  const bool gated = uint32_t(ctx.lr) == 0x8330D304 && ctx.r4.u32 == 0x10 &&
                     nhl::online::TeamPlayGame() && On() && !nhl::observer::On();
  const uint32_t entries = ctx.r3.u32;
  __imp__sub_8360DAD8(ctx, base);
  if (!gated) return;
  uint32_t valid = 0, members = 0;
  for (uint32_t i = 0; i < 12; ++i) {
    const uint32_t entry = entries + 8 * i;
    if (!REX_LOAD_U8(entry + 4)) continue;
    valid |= 1u << i;
    if (REX_LOAD_U32(entry) & 0x200) members |= 1u << i;
  }
  if (valid & ~g_sync_members) g_sync_members_seen = false;
  if (!g_sync_members_seen && valid && members == valid) {
    g_sync_members_seen = true;
    g_sync_members = valid;
    REXLOG_INFO("[story-barrier] SYNCHING: all players entered at index {} (slots {:03X})",
                nhl::probe::StreamIndex(), valid);
  }
  if (!g_sync_members_seen) {
    if ((ctx.r3.u32 & 0xFF) && !g_sync_wait_logged) {
      g_sync_wait_logged = true;
      REXLOG_INFO("[story-barrier] SYNCHING: held early ready at index {} (entered {:03X}, valid {:03X})",
                  nhl::probe::StreamIndex(), members, valid);
    }
    ctx.r3.u64 = 0;
  }
}

extern "C" REX_FUNC(sub_82E268C0) {
  const uint32_t game = ctx.r3.u32;
  const uint32_t cur = REX_LOAD_U32(game + 0x2C);
  const uint32_t req = REX_LOAD_U32(game + 0x30);
  const uint32_t state = REX_LOAD_U32(kSitcom);
  const bool gated = state == g_gates[0].state || state == g_gates[1].state;
  if (On() && gated && cur == 2 && req != 2 && req != 3) {
    if (!g_holding) {
      g_holding = true;
      g_held_from = nhl::probe::StreamIndex();
      REXLOG_INFO("[story-barrier] sub-state {} -> {} held in {} at index {}", cur, req,
                  state == g_gates[0].state ? g_gates[0].name : g_gates[1].name, g_held_from);
    }
    REX_STORE_U32(game + 0x30, cur);  // equal: the latch returns with no change and no notify
    __imp__sub_82E268C0(ctx, base);
    REX_STORE_U32(game + 0x30, req);
    return;
  }
  if (g_holding) {
    g_holding = false;
    REXLOG_INFO("[story-barrier] held sub-state released at index {} (held from {}): {} -> {}",
                nhl::probe::StreamIndex(), g_held_from, cur, req);
  }
  __imp__sub_82E268C0(ctx, base);
}

// The gated states' exits (table 0x83AA5B20, +8): STORYTELLER sub_83315EB8, PRE_FACEOFF
// sub_8330D460.
REX_EXTERN(__imp__sub_83315EB8);
REX_EXTERN(__imp__sub_8330D460);

extern "C" REX_FUNC(sub_83315EB8) {
  __imp__sub_83315EB8(ctx, base);
  if (On()) Leave(base, g_gates[0]);
}

extern "C" REX_FUNC(sub_8330D460) {
  __imp__sub_8330D460(ctx, base);
  if (On()) Leave(base, g_gates[1]);
}

// sub_834D52F8(ScriptsManager): presentation scripts done. Only the gated states' calls change.
// sub_8330C9B0 tests the local skip request before the readiness function calls
// sub_834CCF50 / sub_834D51B8 to end scripts. Gate here, before those side effects.
extern "C" REX_FUNC(sub_8330C9B0) {
  const bool gated = g_skip_gate && uint32_t(ctx.lr) == 0x834D536C;
  constexpr uint32_t kPresentationReady = 0x01000000;
  const uint32_t before = gated ? REX_LOAD_U32(kSitcom + 0x24) : 0;
  __imp__sub_8330C9B0(ctx, base);
  if (!gated) return;
  const bool requested = (ctx.r3.u32 & 0xFF) != 0;
  if (requested && !nhl::observer::On() && !g_skip_gate->skipped) {
    g_skip_gate->skipped = true;
    REXLOG_INFO("[story-barrier] {}: skip vote at index {}", g_skip_gate->name,
                nhl::probe::StreamIndex());
  }
  const bool allowed = ReadStaged(base, *g_skip_gate).all_skipped;
  // The native predicate consumes local requests AND clears this ready latch
  // (0x8330CAD0). Consume the request normally, but defer the latch side effect
  // with the skip result. Otherwise one voter changes the native state early.
  const uint32_t flags = REX_LOAD_U32(kSitcom + 0x24);
  if (allowed) REX_STORE_U32(kSitcom + 0x24, flags & ~kPresentationReady);
  else if (requested)
    REX_STORE_U32(kSitcom + 0x24, (flags & ~kPresentationReady) | (before & kPresentationReady));
  ctx.r3.u64 = allowed ? 1 : 0;
}

extern "C" REX_FUNC(sub_834D52F8) {
  const uint32_t lr = uint32_t(ctx.lr);
  const uint32_t scripts = ctx.r3.u32;
  const bool running = ((REX_LOAD_U8(scripts + 1004) | REX_LOAD_U8(scripts + 1384)) & 0x80) != 0;
  Gate* const previous = g_skip_gate;
  g_skip_gate = nullptr;
  if (On()) {
    const uint32_t state = REX_LOAD_U32(kSitcom);
    for (Gate& g : g_gates)
      if (state == g.state && lr == g.ready_call) g_skip_gate = &g;
  }
  __imp__sub_834D52F8(ctx, base);
  g_skip_gate = previous;
  if (!On()) return;
  const uint32_t state = REX_LOAD_U32(kSitcom);
  for (Gate& g : g_gates)
    if (state != g.state) Leave(base, g);  // in case the state was left without its exit running
  for (Gate& g : g_gates) {
    if (state != g.state || lr != g.ready_call) continue;
    const bool local = (ctx.r3.u32 & 0xFF) != 0;
    const uint32_t index = nhl::probe::StreamIndex();
    if (local && g.local_ready_at < 0) {
      g.local_ready_at = index;
    }
    Publish(base, g, true, !local, g.skipped && running);
    const Staged s = ReadStaged(base, g);
    // The fallback counts records from the first one where every slot shows In: that record is
    // the same on every copy (the SITCOM age is not: copies can enter a state on different
    // records, as at the pre-game story).
    if (s.all_in && g.all_in_at < 0) g.all_in_at = index;
    // Same on every copy: it comes from the staged record, like all_in_at.
    if (s.all_in && s.any_ready && g.first_ready_at < 0) g.first_ready_at = index;
    const bool stragglers = kStragglerRecords > 0 && s.any_busy && g.first_ready_at >= 0 &&
                            int64_t(index) - g.first_ready_at >= kStragglerRecords;
    const bool fallback = (g.all_in_at >= 0 && int64_t(index) - g.all_in_at >= kFallbackRecords) ||
                          REX_LOAD_U32(kSitcom + 0x1C) >= 2 * kFallbackRecords;
    const bool ready = s.all_skipped || (s.all_in && !s.any_busy) || stragglers || fallback;
    if (ready && !g.logged) {
      g.logged = true;
      REXLOG_INFO("[story-barrier] {}: local ready at index {}, all in at {}, all ready at index {}{}", g.name,
                  g.local_ready_at, g.all_in_at, index,
                  s.all_skipped ? " (unanimous skip)"
                  : stragglers ? fmt::format(" (first ready at {}, busy slots {:03X} cut, skipped {:03X})",
                                           g.first_ready_at, s.busy_mask, s.skipped_mask)
                  : fallback ? fmt::format(" (fallback, busy slots {:03X})", s.busy_mask)
                             : "");
    }
    ctx.r3.u64 = ready ? 1 : 0;
  }
}
