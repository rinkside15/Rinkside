// GM Connected's ice: the GM Connected logo where the Stanley Cup Playoffs logo goes
// (documentation/online/gm-connected.md, "GM Connected ice logo").
//
// The ice pieces' ad decals are ice_hotspot_0_<id> / ice_hotspot_1_<id> (online/client/match/three_on_three.cpp,
// sub_8369D298); the playoffs' look puts id 5, the Stanley Cup Playoffs logo, on kPlayoffSlots. In a GM
// Connected game those slots take id 5 in every game, and shared/filesystem/loose_tree_device.cpp serves id 5's two
// files with the GM Connected logo (nhl::branding::GmcIceLogo) while GM Connected is open. Offline playoffs
// keep the Stanley Cup logo.
//
// "Open" is from GM Connected's series (online/client/gm-connected/gmc32.cpp) until the main menu shows (online/client/social/friends_invites.cpp
// OnAssetOpen). nhl_gmc32 alone stayed on after GM Connected was left (no other mode makes a series, and any
// talk with the league service turns it on), so the logo showed in Play Now, Versus, EASHL and HUT games too.
//
// Dev: NHL_ICE_PROBE=1 logs each ad slot's id as it loads; NHL_ICE_ADS="slot=id,..." forces ids in any game
// (to find which slot is where on the ice). NHL_GMC_ICE=0 turns the logo off.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>

#include <rex/logging.h>

#include "online/client/gm-connected/gmc32.h"
#include "online/client/network/online.h"

namespace {

std::atomic<bool> g_open{false};
constexpr uint16_t kPlayoffsLogo = 5;  // 6 is its French version
constexpr uint32_t kPlayoffSlots[] = {7, 8};

bool Env(const char *name, char want) {
  const char *v = std::getenv(name);
  return v && *v == want;
}

const std::map<uint32_t, uint16_t> &Forced() {
  static const std::map<uint32_t, uint16_t> forced = [] {
    std::map<uint32_t, uint16_t> out;
    const char *v = std::getenv("NHL_ICE_ADS");
    std::string s = v ? v : "";
    size_t at = 0;
    while (at < s.size()) {
      size_t end = s.find(',', at);
      if (end == std::string::npos) end = s.size();
      const std::string item = s.substr(at, end - at);
      const size_t eq = item.find('=');
      if (eq != std::string::npos) out[uint32_t(std::stoul(item.substr(0, eq)))] = uint16_t(std::stoul(item.substr(eq + 1)));
      at = end + 1;
    }
    return out;
  }();
  return forced;
}

}  // namespace

namespace nhl::online {

bool GmcIce() {
  static const bool off = Env("NHL_GMC_ICE", '0');
  return !off && g_open.load(std::memory_order_relaxed) && nhl_gmc32 && !nhl_gmc32_offline;
}

void GmcIceOpen(bool open) {
  if (g_open.exchange(open, std::memory_order_relaxed) != open)
    REXLOG_INFO("[gmc] ice logo {}", open ? "on (GM Connected opened)" : "off (main menu)");
}

uint16_t GmcIceLogoId() { return kPlayoffsLogo; }

int IceAd(uint32_t slot, uint16_t id) {
  static const bool probe = Env("NHL_ICE_PROBE", '1');
  int out = -1;
  if (auto f = Forced().find(slot); f != Forced().end()) {
    out = f->second;
  } else if (GmcIce()) {
    for (uint32_t s : kPlayoffSlots)
      if (s == slot) out = kPlayoffsLogo;
  }
  if (out < 0) out = IcePartnerAd(slot, id);
  if (probe) REXLOG_INFO("[ice] slot {} ad {}{}", slot, id, out >= 0 ? " -> " + std::to_string(out) : std::string());
  return out;
}

}  // namespace nhl::online
