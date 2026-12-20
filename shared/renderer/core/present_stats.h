#pragma once
// The frame rate the player sees, for code off the render thread (the website broadcaster,
// online/client/spectating/broadcast.cpp, watches it to stop streaming before the game slows).
// Written once a second by NhlEnhancementsDialog::UpdatePresentStats.
#include <atomic>
#include <cstdint>

namespace nhl::present_stats {

inline std::atomic<float> fps{0.0f};         // presented frames per second, last window
inline std::atomic<float> slowest_ms{0.0f};  // the longest frame in it
inline std::atomic<uint64_t> windows{0};     // windows measured so far (changes each second)

}  // namespace nhl::present_stats
