// Guest frame-rate cap (see src/frame_pacing.cpp).

#pragma once

#include <cstdint>

namespace nhl::frame_pacing {

// Applies a frame-rate cap: 0 = the game's own pacing (pass-through), -1 =
// uncapped, otherwise frames per second. NHL_FPS_CAP overrides `fps_cap`. Sets
// the SDK guest_vblank_rate cvar, so it must run before the GPU is set up.
void Configure(int32_t fps_cap);

}  // namespace nhl::frame_pacing
