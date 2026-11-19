// Sim-pass determinism, experiment A8 (docs/netcode-plan-detail.md, the A8 camera-gating note):
// on in online games (see g_gate), NHL_DET_CAMGATE=1 elsewhere. Makes "a cut-in camera is
// live" depend only on sim-thread state that every copy shares.
//
// UIN (sub_8351C178) skips all human input on A ticks where NHLCameras vfn 0x280
// (sub_83462E58: cut-in id +0x1A0 != 0 and cut-in camera +0x14 != null) is true, and the
// B-tick ScriptsManager (0x834D2AB8) reads it too. Two things make that per copy:
// - the render thread's camera update (vfn 0x28) zeroes +0x1A0 and clears the kill flag
//   +0x1C8 at render-timed moments, outside the camera lock;
// - the pre-faceoff cut-in (sub_834C6C90) is never created on a copy whose own profile
//   camera (vfn 0x1E8, +0x1BC) is Broadcast (5) or TrueBroadcast (0xB).
// With the switch on, inside a sim pass:
// - vfn 0x280 returns a shadow flag instead, set by vfn 0xC4 (sub_834677A0) with a non-zero
//   id and cleared by vfn 0xC4(0), by vfn 0x34 (sub_83467988) while play runs
//   (AD 0x83C87508 +0xC9 == 0) and by the camera reset sub_83454748;
// - sub_834C6C90 sees a non-broadcast camera id, so every copy creates and clears the
//   pre-faceoff cut-in on the same ticks. A Broadcast/TrueBroadcast player now sees the
//   pre-faceoff camera like everyone else.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"
#include "sim_pass.h"
#include "src/online/observer.h"

namespace {

constexpr uint32_t kStoppage = 0x83C87508 + 0xC9;  // AD byte: play stopped

// On in every online game (NHL_ONLINE set, as the launcher's Play does): without it a
// Team Play / EASHL lobby can split in two at the opening faceoff. A human who moves during
// the pre-faceoff cut-in is applied on the copies where the cut-in is already gone (a
// Broadcast camera, or a render thread that cleared it a frame early) and ignored on the
// others, so the line-up differs from the first tick (prod 2026-11-07, game 2228: two of
// seven copies out of step at the first sync record, two skaters offset by 0.2-0.35 with
// identical speeds). Every copy has to run it. NHL_DET_CAMGATE=1 / =0 forces it on / off.
const bool g_gate = [] {
  if (const char* v = std::getenv("NHL_DET_CAMGATE"); v && *v) return std::strcmp(v, "0") != 0;
  const char* online = std::getenv("NHL_ONLINE");
  return online && *online && std::strcmp(online, "0") != 0;
}();

std::atomic<bool> g_cut_in{false};  // the reset can run off the sim thread
// Sim thread only.
thread_local bool t_pre_faceoff = false;
uint64_t g_gate_reads = 0, g_gated = 0, g_differs = 0;
// Since the last desync-trace record (CamGateTakeCounts): sim reads that were gated, and reads
// where this copy's own camera disagreed with the shared flag. Sim thread only.
uint32_t g_rec_gated = 0, g_rec_differs = 0;

}  // namespace

// vfn 0x280: a cut-in camera is live.
extern "C" REX_FUNC(sub_83462E58) {
  __imp__sub_83462E58(ctx, base);
  if (!g_gate || !InSimPass()) return;
  const bool live = ctx.r3.u8 != 0, cut_in = g_cut_in.load(std::memory_order_relaxed);
  ++g_gate_reads;
  g_gated += cut_in;
  g_differs += live != cut_in;
  g_rec_gated += cut_in;
  g_rec_differs += live != cut_in;
  if (g_gate_reads % 600 == 0)
    REXLOG_INFO("[det] camgate: {} sim reads, {} gated, {} where the camera itself said otherwise", g_gate_reads,
                g_gated, g_differs);
  ctx.r3.u64 = cut_in;
}

// These three are hooked in src/camera_director_lock.cpp, which runs them inside its lock;
// each calls the original itself.
// vfn 0xC4(id, target, extra, mode): create (id != 0) or destroy the cut-in.
void CamGateCutIn(PPCContext& ctx, uint8_t* base) {
  const bool create = ctx.r4.u32 != 0;
  __imp__sub_834677A0(ctx, base);
  if (g_gate && InSimPass()) g_cut_in.store(create, std::memory_order_relaxed);
}

// vfn 0x34: AI1's per-tick cut-in kill.
void CamGateCutInKill(PPCContext& ctx, uint8_t* base) {
  __imp__sub_83467988(ctx, base);
  if (g_gate && InSimPass() && REX_LOAD_U8(kStoppage) == 0) g_cut_in.store(false, std::memory_order_relaxed);
}

// Camera reset (construction and re-init): zeroes +0x1A0 and +0x14. It also runs on the render
// thread, at render-timed moments that differ per copy: clearing the shared flag there let one
// copy apply human input on ticks the others still gated. Only a reset inside a sim pass
// clears it; the match load and StartMatch (CamGateMatchStart) clear it on every copy.
void CamGateReset(PPCContext& ctx, uint8_t* base) {
  __imp__sub_83454748(ctx, base);
  if (!g_gate) return;
  if (InSimPass()) {
    g_cut_in.store(false, std::memory_order_relaxed);
    return;
  }
  static std::atomic<uint32_t> ignored{0};
  const uint32_t n = ++ignored;
  if (n <= 8 || n % 100 == 0)
    REXLOG_INFO("[det] camgate: camera reset off the sim pass left the shared flag alone (cut-in {}, {} times)",
                g_cut_in.load(std::memory_order_relaxed) ? "on" : "off", n);
}

// Match load (ScriptsManager constructor) and netcode StartMatch: the same point on every copy.
void CamGateMatchStart() {
  if (g_gate) g_cut_in.store(false, std::memory_order_relaxed);
}

extern "C" REX_FUNC(sub_834C6C90) {
  t_pre_faceoff = g_gate && InSimPass();
  __imp__sub_834C6C90(ctx, base);
  t_pre_faceoff = false;
}

// vfn 0x1E8: the requested (profile) camera id. sub_834C6C90 only tests it against 5/0xB.
extern "C" REX_FUNC(sub_83462FE0) {
  __imp__sub_83462FE0(ctx, base);
  nhl::observer::NoteCamera(ctx.r3.u32, g_gate);
  if (t_pre_faceoff && (ctx.r3.u32 == 5 || ctx.r3.u32 == 0xB)) ctx.r3.u64 = 1;
  // The observer's camera (src/online/observer_camera.cpp) keeps +0x1BC out of {5, 0xB}; this
  // covers a profile's broadcast id until its first frame rewrites the field.
  if (nhl::observer::On() && (ctx.r3.u32 == 5 || ctx.r3.u32 == 0xB)) ctx.r3.u64 = 2;
}

// For the desync trace's spare record byte: low nibble = gated sim reads since the last record,
// high nibble = reads where this copy's camera said otherwise (each saturating at 15). Copies
// that part at a faceoff with different nibbles gated human input on different ticks.
uint8_t CamGateTakeCounts() {
  const uint32_t g = g_rec_gated < 15 ? g_rec_gated : 15, d = g_rec_differs < 15 ? g_rec_differs : 15;
  g_rec_gated = g_rec_differs = 0;
  return uint8_t(g | (d << 4));
}
