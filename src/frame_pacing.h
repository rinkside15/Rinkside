// Guest frame-rate cap (see src/frame_pacing.cpp).

#pragma once

#include <cstdint>

namespace nhl::frame_pacing {

// Applies a frame-rate cap: 0 = the game's own pacing (pass-through), -1 =
// uncapped, otherwise frames per second. NHL_FPS_CAP overrides `fps_cap`. Sets
// the SDK guest_vblank_rate cvar, so it must run before the GPU is set up.
// Uncapped disables host V-Sync. Lockstep netplay retains its original pacing.
void Configure(int32_t fps_cap);

// True while a match is being played: the game presents at interval 1 in
// gameplay and 2 in its menus (read before the cap rewrites it).
bool InGameplay();

}  // namespace nhl::frame_pacing
