// GM Connected with 32 teams: the mode switch (src/online/gmc32.h, docs/gmc-32-teams.md).
//
// The game's league code is shared by offline Season / Be a GM / Be a Pro and GM Connected. The
// changed functions (gmc32_patched.gen.cpp) always give their objects room for 32 NHL teams; what
// they count (30 or 32 NHL teams, 60 or 64 league teams) follows nhl_gmc32:
// - on when the front end opens GM Connected (its "series", nhl_gmc32_series) and when the game
//   talks to the league service (src/online/online.cpp);
// - off when the front end opens another mode, and when an offline league is set up (its NHL and
//   farm lists are written in code, sub_82B28FB0 / sub_82B3DFC8, which GM Connected never runs).
// NHL_GMC32=1 / 0 forces it (dev).

#include "src/online/gmc32.h"

#include <cstdlib>
#include <mutex>
#include <unordered_set>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

extern "C" int nhl_gmc32 = 0;

namespace {
constexpr uint32_t kGmcSeries = 5;  // sub_82A731E0's kind for GM Connected
}  // namespace

namespace {
int Forced() {
  static const int forced = [] {
    const char* v = std::getenv("NHL_GMC32");
    return v && *v ? (*v == '0' ? 0 : 1) : -1;
  }();
  return forced;
}
}  // namespace

extern "C" void nhl_gmc32_enter() {
  if (Forced() >= 0) {
    nhl_gmc32 = Forced();
    return;
  }
  if (!nhl_gmc32) REXLOG_INFO("[gmc32] GM Connected: 32 NHL teams");
  nhl_gmc32 = 1;
}

extern "C" void nhl_gmc32_leave() {
  if (Forced() >= 0) {
    nhl_gmc32 = Forced();
    return;
  }
  if (nhl_gmc32) REXLOG_INFO("[gmc32] an offline league: 30 NHL teams");
  nhl_gmc32 = 0;
}

extern "C" void nhl_gmc32_probe(uint32_t function) {
  static const bool on = [] {
    const char* v = std::getenv("NHL_GMC32_PROBE");
    return v && *v && *v != '0';
  }();
  if (!on) return;
  static std::mutex m;
  static std::unordered_set<uint32_t> seen;
  std::lock_guard lock(m);
  if (seen.insert(function).second)
    REXLOG_INFO("[gmc32] probe: sub_{:08X} first called (mode {})", function, nhl_gmc32);
}

extern "C" void nhl_gmc32_note(uint32_t what, uint32_t a, uint32_t b) {
  static const bool on = [] {
    const char* v = std::getenv("NHL_GMC32_PROBE");
    return v && *v && *v != '0';
  }();
  if (on) REXLOG_INFO("[gmc32] note {:08X}: {:08X} {:08X} (mode {})", what, a, b, nhl_gmc32);
}

// sub_82A731E0(r3 = kind): the front end makes its "series" (the teams and competitions its menus list,
// *0x83BD9784) when a mode opens; GM Connected's is kind 5. Its NHL competition is written in code
// (sub_82A1E910), so the mode has to be set before it is made.
extern "C" void nhl_gmc32_series(uint32_t kind) {
  if (kind == kGmcSeries) nhl_gmc32_enter();
  else nhl_gmc32_leave();
}
