// Dev: hardware write watchpoints on guest memory (NHL_WATCH, src/dev_watch.cpp).
#pragma once

#include <cstdint>
#include <string>

namespace nhl::dev {

// Arms NHL_WATCH's addresses on every thread; `guest_base` is the host address
// of guest address 0. Does nothing unless NHL_WATCH is set.
void StartWatch(uint8_t* guest_base);

// The calling thread's guest call chain ("sub_A <- sub_B <- ...", up to `max`).
std::string GuestCallers(int max);

}  // namespace nhl::dev
