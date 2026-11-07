// Match cameras: one thread at a time in the camera director's end orientation.
//
// The follow cameras (gameplay, shootout, goal and replay cut-ins, Be a Pro / practice)
// mirror their target along the rink when camera state byte +833 ([0x83C9152C]) is 1.
// That byte is the director's end orientation (director = *(0x83B6DD00), vtable
// 0x82233598): getter vf+328 sub_83463040 returns byte +458, or +459 while +461 is set.
//
// Two threads work on it at once:
// - the render thread's director update (sub_83468230) refreshes the camera state every
//   frame through sub_834665C0, and sets +461 while it updates the cut-in camera;
// - the sim thread creates and kills cut-ins (vf+0xC4 sub_834677A0 at goals, shootout
//   attempts, penalty shots, faceoffs; vf+0x34 sub_83467988 every tick), which refresh
//   the same state, and sub_83468D50 sets +459 and +461 around the cut-in's setup;
//   a shootout attempt or penalty shot (sub_83454C70) writes +458 through vf+84.
//
// sub_834665C0 reads the orientation into +833, then asks vf+84 (sub_83434428) for the
// orientation of situations 1 and 12, which WRITES each answer into +458, reads it back
// into +834 / +835 and finally puts +833 back with the setter. A thread that reads +458
// inside that window (or while the other thread has +461 set, when +459 is stale)
// gets the wrong end, stores it into +833 and then "restores" it into +458 for good:
// from then on every follow camera frames the mirror image of its target, so it pans
// the other way as the player skates and drifts off into the boards and the crowd.
// Seen as: shootouts and penalty shots, Test on Ice with an EASHL pro, the goal camera
// that no longer stays on the scorer. The Xbox 360's timing rarely let the two meet.
//
// Each of these functions now holds one recursive lock. They only touch camera data,
// but they make virtual calls into the game, so a lock that cannot be had within a few
// milliseconds is given up and the call runs as before (no deadlock with game locks).
// NHL_CAM_LOCK=0 turns it off (for comparison).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_83468230);
REX_EXTERN(__imp__sub_83468D50);
REX_EXTERN(__imp__sub_83454C70);

// src/camera_probe.cpp (NHL_CAM_PROBE=1).
void CamProbeRefreshed(uint8_t* base);
void CamProbeCutIn(PPCContext& ctx, uint8_t* base);
void CamProbeCutInOrientation(PPCContext& ctx, uint8_t* base);
// src/sim_camera_gate.cpp (NHL_DET_CAMGATE) and src/online/observer_camera.cpp (the spectator's
// camera) hook the same functions; they run inside the lock and call the originals themselves.
void CamGateCutIn(PPCContext& ctx, uint8_t* base);
void CamGateCutInKill(PPCContext& ctx, uint8_t* base);
void CamGateReset(PPCContext& ctx, uint8_t* base);
void ObserverCameraRefresh(PPCContext& ctx, uint8_t* base);

namespace {

const bool g_enabled = [] {
  const char* v = std::getenv("NHL_CAM_LOCK");
  return !(v && std::strcmp(v, "0") == 0);
}();

std::recursive_timed_mutex g_director;
std::atomic<uint64_t> g_waited{0}, g_gave_up{0};

template <void (*Original)(PPCContext&, uint8_t*)>
void Locked(PPCContext& ctx, uint8_t* base) {
  if (!g_enabled) return Original(ctx, base);
  std::unique_lock lock(g_director, std::try_to_lock);
  if (!lock.owns_lock()) {
    const uint64_t waited = ++g_waited;
    if (!lock.try_lock_for(std::chrono::milliseconds(4))) {
      const uint64_t gave_up = ++g_gave_up;
      if (gave_up <= 4 || gave_up % 1000 == 0)
        REXLOG_WARN("[camera-lock] director busy for 4 ms, running unlocked ({} times)", gave_up);
    } else if (waited <= 4 || waited % 10000 == 0) {
      REXLOG_INFO("[camera-lock] sim and render threads met in the camera director ({} times)", waited);
    }
  }
  Original(ctx, base);
}

}  // namespace

// Camera state refresh (end orientation into +833..+835).
extern "C" REX_FUNC(sub_834665C0) {
  Locked<ObserverCameraRefresh>(ctx, base);
  CamProbeRefreshed(base);
}

// Director update (render thread): sets +461 around the cut-in camera's update.
extern "C" REX_FUNC(sub_83468230) { Locked<__imp__sub_83468230>(ctx, base); }

// Cut-in setup: +459 = +458 (or flipped), +461 = 1 while the cut-in initialises.
extern "C" REX_FUNC(sub_83468D50) {
  CamProbeCutInOrientation(ctx, base);
  Locked<__imp__sub_83468D50>(ctx, base);
}

// vf+0xC4: create (id != 0) or destroy the cut-in.
extern "C" REX_FUNC(sub_834677A0) {
  CamProbeCutIn(ctx, base);
  Locked<CamGateCutIn>(ctx, base);
}

// vf+0x34: per-tick cut-in kill.
extern "C" REX_FUNC(sub_83467988) { Locked<CamGateCutInKill>(ctx, base); }

// Shootout / penalty shot attempt setup (sim thread): +532 from the shooter, then vf+84
// situation 15 writes +458.
extern "C" REX_FUNC(sub_83454C70) { Locked<__imp__sub_83454C70>(ctx, base); }

// Director reset (construction and re-init).
extern "C" REX_FUNC(sub_83454748) { Locked<CamGateReset>(ctx, base); }
