// Player crash reports (shared/diagnostics/crash_report.cpp): a fatal fault writes logs/crash_<time>.txt
// next to the exe, which the launcher uploads.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nhl::crash {

// Installs the handlers; `guest_base` is the host address of guest address 0.
void Install(uint8_t* guest_base);

// For the freeze report (shared/diagnostics/hang_watchdog.cpp), after Install:
// where a host code address is ("exe+0x1234 sub_82450000+0x40", "vulkan-1.dll+0x5678").
void FormatWhere(uintptr_t pc, char* out, size_t size);
const wchar_t* ReportDir();  // <exe dir>\logs
const char* Version();       // NHL_RINKSIDE_VERSION, "?" without
bool Online();

}  // namespace nhl::crash
