// The centre-zone partner logos on every ice: Zamboni.gg and RinkSide on two of the four ice ads beside the
// center circle (documentation/game/frontend-and-assets.md, "Centre-ice partner logos").
//
// The four ads are ad slots 3-6 (ice_hotspot_0_<id>, online/client/match/three_on_three.cpp sub_8369D298). Branding
// clears every sponsor ad to plain ice, so those slots showed nothing. Two of them now take ad ids no NHL
// rink uses (Swiss arena ads), and shared/filesystem/loose_tree_device.cpp serves those two ads' files with the partner
// logos (nhl::branding::IcePartnerLogo). Any other slot that carries one of those ids gets the blank ad, so
// each logo shows once. The other two centre-zone slots stay plain.
//
// Dev: NHL_ICE_PARTNERS=0 turns them off.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "shared/frontend/branding.h"
#include "online/client/network/online.h"

namespace {

using nhl::branding::IcePartner;

struct Partner {
  uint32_t slot;  // the ad slot it takes
  uint16_t ad;    // the ad id whose file holds it
  IcePartner art;
};
// With the center line across the screen: slot 3 the top right ad, slot 6 the bottom left (4 is top left,
// 5 bottom right).
constexpr Partner kPartners[] = {
    {3, 40, IcePartner::kZamboni},   // 40: Vaillant Arena
    {6, 42, IcePartner::kRinkSide},  // 42: Kolping Arena
};

bool On() {
  static const bool on = [] {
    const char *v = std::getenv("NHL_ICE_PARTNERS");
    return !(v && *v == '0');
  }();
  return on;
}

}  // namespace

namespace nhl::online {

int IcePartnerAd(uint32_t slot, uint16_t id) {
  if (!On()) return -1;
  for (const Partner &p : kPartners)
    if (p.slot == slot) return p.ad;
  for (const Partner &p : kPartners)
    if (p.ad == id) return 0;
  return -1;
}

bool IsIcePartnerAd(int id) {
  for (const Partner &p : kPartners)
    if (p.ad == id) return On();
  return false;
}

nhl::branding::IcePartner IcePartnerFile(std::string_view name) {
  if (!On()) return IcePartner::kNone;
  for (const Partner &p : kPartners) {
    const std::string file = "ice_hotspot_0_" + std::to_string(p.ad) + "_cm.rx2";
    if (name.size() == file.size() &&
        std::equal(name.begin(), name.end(), file.begin(), [](char a, char b) { return std::tolower(a) == b; }))
      return p.art;
  }
  return IcePartner::kNone;
}

}  // namespace nhl::online
