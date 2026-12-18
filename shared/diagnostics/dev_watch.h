// Dev: hardware write watchpoints on guest memory (NHL_WATCH, shared/diagnostics/dev_watch.cpp).
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace nhl::dev {

// DbgHelp is single-threaded: every caller in the game (this file, the CPU sampler,
// NHL_AUDIO_PROF) holds this around its DbgHelp calls. Recursive: Chain calls SymbolOf.
std::recursive_mutex& DbgHelpMutex();

// Arms NHL_WATCH's addresses on every thread; `guest_base` is the host address
// of guest address 0. Does nothing unless NHL_WATCH is set.
void StartWatch(uint8_t* guest_base);

// Adds a watch on reads (and writes) of `len` bytes at a guest address, for a probe
// that finds the address at run time; needs NHL_WATCH_READS_LATER=1 at launch.
// False when all four slots are taken.
bool WatchReads(uint32_t guest, int len);

// The calling thread's guest call chain ("sub_A <- sub_B <- ...", up to `max`).
std::string GuestCallers(int max);

}  // namespace nhl::dev
