#pragma once

#include <cstdint>

struct PPCContext;

namespace nhl::team_play {
bool TeamPlayLines();
// Called after each simulation A tick, before the ice trace.
void UpdateLines(PPCContext& ctx, uint8_t* base);
}  // namespace nhl::team_play
