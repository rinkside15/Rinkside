// Present back-pressure: keeps the game from running far ahead of the frames
// actually shown on screen.
//
// The guest swaps into a 3-image mailbox and the host presenter shows the
// newest image whenever the UI thread paints. Nothing ties the guest's frame
// rate to presentation, so uncapped (or above what the GPU and the desktop
// compositor can present) the game keeps the GPU saturated while presents fall
// further and further behind: measured on-screen rates decayed from ~200 to
// ~10 fps within seconds while the game kept swapping at ~200/s.
//
// The command processor calls WaitForPresenter() after each guest swap; it
// blocks until the presenter has shown a frame no more than NHL_PRESENT_AHEAD
// (default 2, 0 = off) swaps behind, with a short timeout. The UI-thread paint
// (the enhancements overlay draws once per present) reports progress through
// NotePresentedSwap(). If nothing has been presented recently (minimized or
// hidden window), the wait is skipped.

#pragma once

#include <cstdint>

namespace nhl::graphics {

// UI thread, once per present that showed guest swap number `swap` (the count
// from VkSwapCount() at that time).
void NotePresentedSwap(uint64_t swap);

// Command-processor thread, after guest swap number `swap` was issued.
void WaitForPresenter(uint64_t swap);

}  // namespace nhl::graphics
