// Create Game Session for Online Team Play (the lobby's Team Play sessions, EASHL > Lobby):
// OTP Club Rules on by default (a drop-in with the players' EASHL pros), and an Ejections row
// under Penalties, off by default: off, a major's 5 minutes end and the player comes back (the
// EASHL rule, src/online/match_rules.cpp); on, majors bring game misconducts as offline.
//
// The online game settings are numbered 0..26 (sub_831ED858 registers them through
// sub_831ECC80(settings, id, count, values[], labels[], any, any label), with tables by number:
//   0x83A968C8  the key views name it by ("GPEN", "CLBRULE")
//   0x839ACBC8  its game attribute ("Penalties", "ClubRules": what the Blaze game carries; one
//               copy per source file that includes the table, kAttributeTables, and
//               sub_831ECC80 names the setting from the one at 0x83A97868)
//   0x82179FC0  the row's text key, 0x8217A030 its help text key, 0x82179F50 its default
// Every view gets a row for each setting the game registers (47 with the generic OSDK ones),
// made when the view is; a setting registered later is in no view (a row naming it finds
// nothing and the game crashes), so Ejections takes a registered setting RinkSide has no use
// for: 21, EA SPORTS Arena's tournament round (key godTournyRND, attribute
// GodMatchupTournyRound, values 0-3; Arena is gone from the menus, tools/ui_patch.py). It is
// registered as attribute "Ejections", values 0/1 labelled TXT_OFF / TXT_ON (Created Plays'
// labels), default 0, texts TXT_EJECTIONS and TXT_EJECTIONS_HELP (tools/roster_default.py).
//
// A view's row is set up by sub_831E76E0(view, key, visible, enabled, ?, any allowed,
// default); Online Team Play's views are built by sub_831E99E8 (the searches' views allow any
// value, default -1; the session views have values: Create Game Session, Play With Friends).
// In those session views the Ejections row is shown after Penalties (GPEN), and Club Rules'
// default (0) becomes 1.
//
// NHL_SESSION_TRACE=1 logs Team Play's view rows; NHL_SESSION_SETTINGS=0 turns all this off.
//
// STATUS (2026-11-04, rig): the OCS view (Team Play's Create Game Session, the lobby's) gets
// both changes (its rows dumped: Ejections visible after Penalties, Club Rules value and
// default 1), yet the screen still lists the old rows with Club Rules off; it only offers
// Restore Default Settings now. The screen's rows come from elsewhere (the OSDK settings
// adaptor behind online.core.settings.SettingManager): not done.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"

REX_EXTERN(__imp__sub_831E76E0);
REX_EXTERN(__imp__sub_831E99E8);

namespace {

constexpr uint32_t kEjections = 21;      // godTournyRND
constexpr uint32_t kCreatedPlays = 6;
constexpr uint32_t kClubRules = 8;    // registered before it, values 0/1 labelled TXT_OFF/TXT_ON
constexpr uint32_t kKeys = 0x83A968C8, kLabels = 0x82179FC0, kHelp = 0x8217A030, kDefaults = 0x82179F50;
constexpr uint32_t kAttributeTables[] = {0x839ACBC8, 0x839C99B0, 0x839CEC40, 0x83A015C0, 0x83A0DA90, 0x83A142D8,
                                         0x83A34040, 0x83A367E8, 0x83A5EDA8, 0x83A63610, 0x83A75400, 0x83A79778,
                                         0x83A7DC80, 0x83A7FFB8, 0x83A90F98, 0x83A97868, 0x83AA2068};

thread_local bool g_otp_views = false;
std::atomic<bool> g_ready{false};       // setting 21 is Ejections
uint32_t g_off = 0, g_on = 0;           // the TXT_OFF / TXT_ON keys (Created Plays' labels)

bool Trace() {
  static const bool on = [] { const char *v = std::getenv("NHL_SESSION_TRACE"); return v && *v == '1'; }();
  return on;
}
bool Enabled() {
  static const bool on = [] { const char *v = std::getenv("NHL_SESSION_SETTINGS"); return !(v && *v == '0'); }();
  return on;
}

uint32_t LoadWord(uint8_t *base, uint32_t va) {
  uint32_t be;
  std::memcpy(&be, base + va, 4);
  return (be >> 24) | ((be >> 8) & 0xFF00) | ((be << 8) & 0xFF0000) | (be << 24);
}

void StoreWord(uint8_t *p, uint32_t value) {
  const uint32_t be = (value >> 24) | ((value >> 8) & 0xFF00) | ((value << 8) & 0xFF0000) | (value << 24);
  std::memcpy(p, &be, 4);
}

// A word of the game's image (the text tables are in its read-only data).
void StoreImage(uint8_t *base, uint32_t va, uint32_t value) {
  uint8_t *p = base + va;
#ifdef _WIN32
  DWORD old = 0;
  const bool changed = VirtualProtect(p, 4, PAGE_READWRITE, &old) != 0;
#endif
  StoreWord(p, value);
#ifdef _WIN32
  if (changed) VirtualProtect(p, 4, old, &old);
#endif
}

uint32_t GuestAlloc(uint32_t size) {
  const uint32_t p = REX_KERNEL_MEMORY()->SystemHeapAlloc((size + 7) & ~7u);
  if (p) std::memset(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t *>(p), 0, size);
  return p;
}

uint32_t GuestText(const char *text) {
  const uint32_t n = uint32_t(std::strlen(text)) + 1;
  const uint32_t p = GuestAlloc(n);
  if (p) std::memcpy(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t *>(p), text, n);
  return p;
}

bool IsText(uint8_t *base, uint32_t va, const char *text) {
  return va && std::memcmp(base + va, text, std::strlen(text) + 1) == 0;
}

std::string Text(uint8_t *base, uint32_t va) {
  std::string s;
  for (uint32_t i = 0; va && i < 48; ++i) {
    const char c = char(base[va + i]);
    if (!c) break;
    s += c;
  }
  return s;
}

// Setting 21's texts, default and attribute become Ejections' (before it is registered).
bool DefineEjections(uint8_t *base) {
  if (!IsText(base, LoadWord(base, kKeys + 4 * kEjections), "godTournyRND")) {
    REXLOG_WARN("[session-settings] setting {} is not Arena's tournament round: no Ejections row", kEjections);
    return false;
  }
  const uint32_t attribute = GuestText("Ejections"), label = GuestText("TXT_EJECTIONS"),
                 help = GuestText("TXT_EJECTIONS_HELP");
  if (!attribute || !label || !help) return false;
  for (const uint32_t table : kAttributeTables)
    if (IsText(base, LoadWord(base, table + 4 * kEjections), "GodMatchupTournyRound") &&
        IsText(base, LoadWord(base, table + 4 * 8), "ClubRules"))
      StoreImage(base, table + 4 * kEjections, attribute);
  StoreImage(base, kLabels + 4 * kEjections, label);
  StoreImage(base, kHelp + 4 * kEjections, help);
  StoreImage(base, kDefaults + 4 * kEjections, 0);
  return true;
}

}  // namespace

namespace nhl::online {

// sub_831ECC80's hook (src/online/online.cpp) calls this first, with its arguments.
void BeforeSettingRegistered(PPCContext &ctx, uint8_t *base) {
  if (!Enabled()) return;
  // OTP Club Rules' own default (a session's settings start from it), before it is registered.
  static std::atomic<bool> club_rules{false};
  if (!club_rules.exchange(true) && LoadWord(base, kDefaults + 4 * kClubRules) == 0)
    StoreImage(base, kDefaults + 4 * kClubRules, 1);
  const uint32_t id = ctx.r4.u32, count = ctx.r5.u32, values = ctx.r6.u32, labels = ctx.r7.u32;
  if (id == kCreatedPlays && count == 2 && values && labels && LoadWord(base, values) == 0 &&
      LoadWord(base, values + 4) == 1) {
    g_off = LoadWord(base, labels);
    g_on = LoadWord(base, labels + 4);
    return;
  }
  if (id != kEjections || !g_off || !g_on || !DefineEjections(base)) return;
  const uint32_t list = GuestAlloc(16);
  if (!list) return;
  uint8_t *p = base + list;
  StoreWord(p, 0);
  StoreWord(p + 4, 1);
  StoreWord(p + 8, g_off);
  StoreWord(p + 12, g_on);
  ctx.r5.u64 = 2;
  ctx.r6.u64 = list;
  ctx.r7.u64 = list + 8;
  ctx.r8.u64 = 0;  // a list of values, no "any"
  ctx.r9.u64 = 0;
  g_ready = true;
  REXLOG_INFO("[session-settings] setting {} registered as Ejections (off / on)", kEjections);
}

}  // namespace nhl::online

extern "C" REX_FUNC(sub_831E99E8) {
  g_otp_views = true;
  __imp__sub_831E99E8(ctx, base);
  g_otp_views = false;
}

extern "C" REX_FUNC(sub_831E76E0) {
  if (Trace() && !g_otp_views)
    REXLOG_INFO("[session-settings] other view {:08X} {} row '{}' (default {})", ctx.r3.u32, Text(base, ctx.r3.u32 + 52),
                Text(base, ctx.r4.u32), int32_t(ctx.r9.u32));
  if (!g_otp_views || !Enabled()) return __imp__sub_831E76E0(ctx, base);
  const uint32_t view = ctx.r3.u32, key = ctx.r4.u32, deflt = ctx.r9.u32;
  const uint64_t r5 = ctx.r5.u64, r6 = ctx.r6.u64, r7 = ctx.r7.u64;
  if (Trace())
    REXLOG_INFO("[session-settings] view {:08X} {} row '{}' ({} {} {} {}, default {})", view, Text(base, view + 52),
                Text(base, key), ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, int32_t(deflt));
  const bool session = deflt != 0xFFFFFFFFu;  // a view with values, not a search's "any"
  if (session && deflt == 0 && IsText(base, key, "CLBRULE")) {
    ctx.r9.u64 = 1;
    REXLOG_INFO("[session-settings] view {:08X}: OTP Club Rules on by default", view);
  }
  __imp__sub_831E76E0(ctx, base);
  if (session && g_ready && IsText(base, key, "GPEN")) {
    ctx.r3.u64 = view;
    ctx.r4.u64 = LoadWord(base, kKeys + 4 * kEjections);
    ctx.r5.u64 = r5;
    ctx.r6.u64 = r6;
    ctx.r7.u64 = r7;
    ctx.r8.u64 = 0;
    ctx.r9.u64 = 0;
    __imp__sub_831E76E0(ctx, base);
    REXLOG_INFO("[session-settings] view {:08X}: Ejections (off) under Penalties", view);
    if (Trace()) {
      const uint32_t count = LoadWord(base, view + 32), data = LoadWord(base, view + 28);
      for (uint32_t i = 0; i < count && i < 64 && data; ++i) {
        const uint32_t e = LoadWord(base, data + 4 * i);
        REXLOG_INFO("[session-settings]  {} row {} '{}' flags {:08X} value '{}' default '{}'", Text(base, view + 52), i,
                    Text(base, LoadWord(base, e + 12)), LoadWord(base, e + 20), Text(base, e + 24), Text(base, e + 36));
      }
    }
  }
}
