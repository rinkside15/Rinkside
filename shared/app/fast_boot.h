// Fast boot (NHL_FAST_BOOT=<speed>, off by default): the boot screens run on
// the guest clock, so it is sped up from module launch until the main menu loads.
#pragma once

#include <string_view>

namespace nhl::fast_boot {
// At module launch: speeds the guest clock up when enabled.
void Start();
// Every loose asset the guest opens; the main menu's ends the speed-up.
void OnAssetOpen(std::string_view path);
}  // namespace nhl::fast_boot
