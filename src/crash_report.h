// Player crash reports (src/crash_report.cpp): a fatal fault writes logs/crash_<time>.txt
// next to the exe, which the launcher uploads.
#pragma once

#include <cstdint>

namespace nhl::crash {

// Installs the handlers; `guest_base` is the host address of guest address 0.
void Install(uint8_t* guest_base);

}  // namespace nhl::crash
