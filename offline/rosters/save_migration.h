#pragma once

#include <rex/types.h>

namespace nhl::saves {
void UpgradeOldRosterSaves(PPCContext& ctx, uint8_t* base);
void ConvertSavesForPwhl(PPCContext& ctx, uint8_t* base);
}  // namespace nhl::saves
