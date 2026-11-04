// The calling guest thread is inside a sim pass (sub_828ADFD8, src/sim_sync_jobs.cpp).
#pragma once

bool InSimPass();

// AI0's update (sub_8340A670, hooked in src/sim_sync_jobs.cpp) ran an A tick. The tick
// clock (src/det_clock.cpp) starts on the first one after a match load.
void OnATick();
