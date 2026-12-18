#pragma once

#include <cstdint>

namespace nhl::online {

// GM Connected's ice (online/client/gm-connected/gmc_ice.cpp): its logo in the playoffs logo's slots while GM Connected is
// open (from its series until the main menu shows, GmcIceOpen); GmcIceLogoId() the ad id that carries it.
// IceAd(slot, id): the id ad slot `slot` takes, -1 its own.
bool GmcIce();
void GmcIceOpen(bool open);
uint16_t GmcIceLogoId();
int IceAd(uint32_t slot, uint16_t id);

}  // namespace nhl::online
