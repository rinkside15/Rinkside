// Menu latency and pacing probe (NHL_MENU_PROBE=1 or =<file>): timestamped events for
// scripts/e2e/menu_bench.ps1 and tools/analysis/menu_bench.py. Off, every call is one load and a branch.
#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include <fmt/format.h>

namespace nhl::menu_probe {

extern const bool g_on;

// Appends "<us> <host tid> <text>" to the probe file; <us> is QueryPerformanceCounter time
// in microseconds, taken on the call.
void Write(const std::string& text);

template <typename... A>
inline void Log(fmt::format_string<A...> f, A&&... args) {
  if (g_on) Write(fmt::format(f, std::forward<A>(args)...));
}

// The guest's pad poll returned these buttons (logs each change of the scripted pad).
void PadSampled(uint16_t buttons);

// A guest wait returned on this thread; asset opens report how long before the open that was.
void OnWaitReturned();
int64_t SinceWaitUs();

}  // namespace nhl::menu_probe
