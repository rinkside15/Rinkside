// Create Game Session for Online Team Play (the lobby's Team Play sessions, EASHL > Lobby):
// OTP Club Rules on by default (a drop-in with the players' EASHL pros), and an Ejections row
// under Penalties, off by default: off, a major's 5 minutes end and the player comes back (the
// EASHL rule, src/online/match_rules.cpp); on, majors bring game misconducts as offline.
//
// The online game settings are numbered 0..26 (sub_831ED858 registers them through
// sub_831ECC80(settings, id, count, values[], labels[], ...)), with tables by number:
//   0x83A968C8  key a view names the setting by ("GPEN", "CLBRULE")
//   0x839ACBC8  its game attribute ("Penalties", "ClubRules": what the Blaze game carries)
//   0x82179FC0  the row's text key, 0x8217A030 its help text key, 0x82179F50 its default
// Setting 12 is "UNUSED" (attribute clubDnfPercent, no text, never registered): it becomes
// Ejections (key EJECT, attribute "Ejections", values 0/1 labelled TXT_OFF/TXT_ON, the texts
// TXT_EJECTIONS and TXT_EJECTIONS_HELP that tools/roster_default.py adds).
//
// A view (a screen's list of settings) gets its rows through sub_831E76E0(view, key, visible,
// enabled, ?, any allowed, default); Online Team Play's views are built by sub_831E99E8 (the
// searches' views allow any value, default -1; the session views have a value: Create Game
// Session, Play With Friends). In those session views the Ejections row follows Penalties
// (GPEN) and Club Rules' default (0) becomes 1.

#include <atomic>
#include <cstdint>
#include <cstring>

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

REX_EXTERN(__imp__sub_831ECC80);
REX_EXTERN(__imp__sub_831E76E0);
REX_EXTERN(__imp__sub_831E99E8);

namespace {

constexpr uint32_t kEjections = 12;
constexpr uint32_t kKeys = 0x83A968C8, kAttributes = 0x839ACBC8, kLabels = 0x82179FC0, kHelp = 0x8217A030,
                   kDefaults = 0x82179F50;
constexpr uint32_t kCreatedPlays = 6;  // the last of sub_831ED210's OFF/ON settings

thread_local bool g_otp_views = false;
uint32_t g_eject_key = 0;

uint32_t GuestText(const char *text) {
  const uint32_t n = uint32_t(std::strlen(text)) + 1;
  const uint32_t p = REX_KERNEL_MEMORY()->SystemHeapAlloc((n + 7) & ~7u);
  if (p) std::memcpy(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t *>(p), text, n);
  return p;
}

// A word of the game's image (the tables are in its read-only data).
void StoreImage(uint8_t *base, uint32_t va, uint32_t value) {
  uint8_t *p = base + va;
#ifdef _WIN32
  DWORD old = 0;
  const bool changed = VirtualProtect(p, 4, PAGE_READWRITE, &old) != 0;
#endif
  const uint32_t be = (value >> 24) | ((value >> 8) & 0xFF00) | ((value << 8) & 0xFF0000) | (value << 24);
  std::memcpy(p, &be, 4);
#ifdef _WIN32
  if (changed) VirtualProtect(p, 4, old, &old);
#endif
}

uint32_t LoadWord(uint8_t *base, uint32_t va) {
  uint32_t be;
  std::memcpy(&be, base + va, 4);
  return (be >> 24) | ((be >> 8) & 0xFF00) | ((be << 8) & 0xFF0000) | (be << 24);
}

bool IsText(uint8_t *base, uint32_t va, const char *text) {
  if (!va) return false;
  const size_t n = std::strlen(text) + 1;
  return std::memcmp(base + va, text, n) == 0;
}

// Setting 12 becomes Ejections, once, before the settings are registered.
void DefineEjections(uint8_t *base) {
  static std::atomic<bool> done{false};
  if (done.exchange(true)) return;
  const uint32_t key = GuestText("EJECT"), attribute = GuestText("Ejections"), label = GuestText("TXT_EJECTIONS"),
                 help = GuestText("TXT_EJECTIONS_HELP");
  if (!key || !attribute || !label || !help) {
    REXLOG_WARN("[session-settings] no guest memory for the Ejections setting");
    return;
  }
  if (!IsText(base, LoadWord(base, kKeys + 4 * kEjections), "UNUSED")) {
    REXLOG_WARN("[session-settings] setting {} is not the unused one: no Ejections setting", kEjections);
    return;
  }
  StoreImage(base, kKeys + 4 * kEjections, key);
  StoreImage(base, kAttributes + 4 * kEjections, attribute);
  StoreImage(base, kLabels + 4 * kEjections, label);
  StoreImage(base, kHelp + 4 * kEjections, help);
  StoreImage(base, kDefaults + 4 * kEjections, 0);
  g_eject_key = key;
}

}  // namespace

namespace nhl::online {

// Called by sub_831ECC80's hook (src/online/online.cpp) before and after each registration.
void BeforeSettingRegistered(uint8_t *base) { DefineEjections(base); }

void AfterSettingRegistered(PPCContext &ctx, uint8_t *base, uint32_t settings, uint32_t id, uint32_t values,
                            uint32_t labels) {
  if (id != kCreatedPlays || !g_eject_key || !values || !labels) return;
  // CreatedPlays' values (0, 1) and labels (TXT_OFF, TXT_ON) are the caller's, still there.
  if (LoadWord(base, values) != 0 || LoadWord(base, values + 4) != 1) return;
  ctx.r3.u64 = settings;
  ctx.r4.u64 = kEjections;
  ctx.r5.u64 = 2;
  ctx.r6.u64 = values;
  ctx.r7.u64 = labels;
  ctx.r8.u64 = 0;
  ctx.r9.u64 = 0;
  __imp__sub_831ECC80(ctx, base);
  REXLOG_INFO("[session-settings] setting {} registered as Ejections (off / on)", kEjections);
}

}  // namespace nhl::online

extern "C" REX_FUNC(sub_831E99E8) {
  g_otp_views = true;
  __imp__sub_831E99E8(ctx, base);
  g_otp_views = false;
}

extern "C" REX_FUNC(sub_831E76E0) {
  if (!g_otp_views) return __imp__sub_831E76E0(ctx, base);
  const uint32_t view = ctx.r3.u32, key = ctx.r4.u32, deflt = ctx.r9.u32;
  const uint64_t r5 = ctx.r5.u64, r6 = ctx.r6.u64, r7 = ctx.r7.u64, r8 = ctx.r8.u64;
  const bool session = deflt != 0xFFFFFFFFu;  // a view with values, not a search's "any"
  if (session && deflt == 0 && IsText(base, key, "CLBRULE")) {
    ctx.r9.u64 = 1;
    REXLOG_INFO("[session-settings] view {:08X}: OTP Club Rules on by default", view);
  }
  __imp__sub_831E76E0(ctx, base);
  if (session && g_eject_key && IsText(base, key, "GPEN")) {
    ctx.r3.u64 = view;
    ctx.r4.u64 = g_eject_key;
    ctx.r5.u64 = r5;
    ctx.r6.u64 = r6;
    ctx.r7.u64 = r7;
    ctx.r8.u64 = r8;
    ctx.r9.u64 = 0;
    __imp__sub_831E76E0(ctx, base);
    REXLOG_INFO("[session-settings] view {:08X}: Ejections (off) under Penalties", view);
  }
}
