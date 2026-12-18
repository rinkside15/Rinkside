// Freeze reports (shared/diagnostics/hang_watchdog.cpp): when the game stops making frames, every thread's
// call stack goes to logs/crash_<time>_hang.txt (the launcher uploads it) and to the log.
#pragma once

namespace nhl::hang {

// Starts the watchdog thread (after nhl::crash::Install). NHL_HANG_WATCHDOG=0 turns it off.
void Start();

// NHL_HANG_TEST=<seconds> (rig check): the guest render thread sleeps 20 s that long after
// its first indicator update, so the game freezes the way a player's did. Called per frame.
void TestStall();

}  // namespace nhl::hang
