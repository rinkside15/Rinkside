#pragma once

#include <cstdint>
#include <string_view>

namespace nhl::branding {
enum class IcePartner;  // shared/frontend/branding.h
}

namespace nhl::online {

// The centre-zone partner logos on every ice (shared/frontend/ice_partners.cpp). IcePartnerAd(slot, id): the id ad
// slot `slot` takes for them, -1 its own; IsIcePartnerAd(id): id carries one; IcePartnerFile(name): the logo
// an icesurface file is served with.
int IcePartnerAd(uint32_t slot, uint16_t id);
bool IsIcePartnerAd(int id);
nhl::branding::IcePartner IcePartnerFile(std::string_view name);

}  // namespace nhl::online
