// A front-end service the game makes once at boot and never again: u32[0x83B6DD58], what
// sub_8289F5B0 returns (one of the getters over the 0x83B6DD00 service table). Its maker
// sub_8316DF10 (from sub_828B0720 at boot) creates it only while the slot is null; nothing in
// the game clears the slot.
//
// 0.29.1 crash reports (13, three players with roster saves, documentation/workflows/
// crash-report-triage.md): "Call to invalid or unregistered function at guest address 0x00000000"
// in Versus team select, at sub_82A2F470's bctrl 0x82A2FA88 (vtable slot +32 of this service,
// reached from the Apt native sub_829C8410 -> sub_82A35DF0, return 0x82A36704). Guest page zero
// is readable (protect_zero off), so a null service reads a null vtable and calls address 0.
// The getter hands out the service; when the slot was set once and is null now, it is made again
// through the game's own maker, and the caller logged.
//
// Test (scripts/null_guards_e2e.ps1): NHL_TEST_NULL_SERVICE=1 empties the slot once, when
// sub_82A2F470 (Versus team select) first asks; NHL_SERVICE_GUARD=0 turns the guard off, which
// then ends the way the reports did.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <set>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {
constexpr uint32_t kService = 0x83B6DD58;
std::atomic<bool> g_seen{false};  // the slot held the service once (boot made it)

bool Env(const char* name, char want) {
  const char* v = std::getenv(name);
  return v && *v == want;
}
}  // namespace

REX_EXTERN(__imp__sub_8289F5B0);
extern "C" REX_FUNC(sub_8289F5B0) {
  static const bool guard = !Env("NHL_SERVICE_GUARD", '0'), inject = Env("NHL_TEST_NULL_SERVICE", '1');
  if (inject && (uint32_t(ctx.lr) & ~0xFFFu) == 0x82A2F000) {
    static std::atomic<bool> done{false};
    if (!done.exchange(true)) {
      REXLOG_WARN("[null-guard] test: the front-end service slot emptied (asked from {:08X})", uint32_t(ctx.lr));
      REX_STORE_U32(kService, 0);
    }
  }
  uint32_t service = REX_LOAD_U32(kService);
  if (service) {
    if (!g_seen.load(std::memory_order_relaxed)) g_seen.store(true, std::memory_order_relaxed);
    ctx.r3.u64 = service;
    return;
  }
  if (guard && g_seen.load(std::memory_order_relaxed)) {
    static std::atomic<int> logged{0};
    const uint32_t caller = uint32_t(ctx.lr);
    {
      rex::CallFrame call(ctx);
      // The getter is a leaf with no frame: the maker runs on the caller's r1, as if the caller had
      // called it (it makes its own 112-byte frame below).
      sub_8316DF10(call.ctx, base);  // the game's maker: creates the service while the slot is null
    }
    service = REX_LOAD_U32(kService);
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] the front-end service (u32[0x83B6DD58]) was null when {:08X} asked; made again: {:08X}",
                  caller, service);
  }
  ctx.r3.u64 = service;
}

// --- An online match's component lookup (lobby-wide abort, 0.27.0-0.29.0: 19 reports, 4 lobbies) ---
// sub_828C20F8(object) asks the container at object +64 for a component (its vtable +8, type
// 0x31745867) and calls the component's +12; no component answers 0. It runs in the simulation
// (from sub_828F0818's tree walk, sub_82E244D0), so with a null container every copy of a lockstep
// match called address 0 on the same tick: "[FATAL] Call to invalid or unregistered function at guest
// address 0x00000000" for the whole lobby within a second. A null object or container now answers 0,
// as for no component, on every copy alike. NHL_TEST_NULL_CONTAINER=<n> (rig): the n-th call sees a
// null container.
REX_EXTERN(__imp__sub_828C20F8);
extern "C" REX_FUNC(sub_828C20F8) {
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_CONTAINER"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const uint32_t object = ctx.r3.u32;
  const bool injected = test > 0 && calls.fetch_add(1) + 1 == test;
  if (!object || !REX_LOAD_U32(object + 64) || injected) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] component lookup on object {:08X} with no container (from {:08X}{}): none",
                  object, uint32_t(ctx.lr), injected ? ", test" : "");
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_828C20F8(ctx, base);
}

// --- A team-for-side ActionScript native (GM Connected draft, 0.30.0: koi) ---
// sub_82AB7010(side) asks the service u32[0x83BD0974] (sub_829C3B58) for an object (its vtable +24)
// and calls that object's +116 with the side, with no null check; its sibling sub_82AB70F8 makes the
// same +24 call and does check for null, so the game expects it to be empty at times. A null object
// reads a null vtable (guest page zero is readable) and calls address 0: "[FATAL] Call to invalid or
// unregistered function at guest address 0x00000000", guest lr 82AB7080, during a 32-team GM Connected
// draft. With no object (or no +116) the native now answers 7777, its own "no team" answer.
// The function is done here instruction for instruction (one guest context through its calls, its
// 112-byte frame) with the check added: a first version called +24 an extra time to check it, which
// is not a plain getter - it made every menu that asks (Play Now, Settings, Customize) several times
// slower (menu_bench: Play Now 569 -> 3047 ms).
// NHL_TEAM_SOURCE_GUARD=0 runs the original; NHL_TEST_NULL_TEAM_SOURCE=<n> (rig): the n-th call sees
// no object.
namespace {
uint32_t CallVirtual(PPCContext& c, uint8_t* base, uint32_t slot) {
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(c.r3.u32) + slot);
  PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
  REX_CALL_INDIRECT_FUNC(fn);
  return c.r3.u32;
}
}  // namespace

REX_EXTERN(__imp__sub_82AB7010);
extern "C" REX_FUNC(sub_82AB7010) {
  static const bool guard = !Env("NHL_TEAM_SOURCE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_TEAM_SOURCE"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const int n = calls.fetch_add(1) + 1;
  if (n == 1) REXLOG_INFO("[null-guard] team-for-side native first called (side {}, from {:08X})", ctx.r4.s32, uint32_t(ctx.lr));
  if (!guard) {
    __imp__sub_82AB7010(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 112);
  c.r30.u64 = ctx.r4.u64;  // the side
  auto answer = [&](uint32_t v) { ctx.r3.u64 = v; };
  sub_8289F5B0(c, base);                       // the front-end service
  if (CallVirtual(c, base, 32) & 0xFF) return answer(0);
  sub_829C3B58(c, base);
  CallVirtual(c, base, 32);
  sub_829C3B58(c, base);
  uint32_t source = CallVirtual(c, base, 24);  // the team source
  const bool injected = test > 0 && n == test;
  if (injected || !source || !REX_LOAD_U32(source) || !REX_LOAD_U32(REX_LOAD_U32(source) + 116)) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8)
      REXLOG_WARN("[null-guard] team-for-side native (side {}, from {:08X}): no team source {:08X}{}; answered 7777",
                  ctx.r4.s32, uint32_t(ctx.lr), injected ? 0u : source, injected ? " (test)" : "");
    return answer(7777);
  }
  c.r4.u64 = c.r30.u64;
  const uint32_t team = CallVirtual(c, base, 116);  // r29
  c.r29.u64 = team;
  c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
  sub_8297CA50(c, base);
  if (!(c.r3.u32 & 0xFF)) {
    c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
    sub_8297CAB0(c, base);
    if (!(c.r3.u32 & 0xFF)) return answer(team);
  }
  sub_82FC9240(c, base);
  const uint32_t id = REX_LOAD_U32(c.r3.u32 + ((c.r30.u32 + 12) << 2));
  c.r31.u64 = id;
  c.r3.u64 = id;
  sub_829C7E00(c, base);
  if ((c.r3.u32 & 0xFF) || int32_t(id) == 130000) return answer(7777);
  answer(team);
}

// --- The team-for-side setter, sub_82AB7250(side r4, team r5) (2026-11-28 review: an abort at guest
// lr 82AB72D0 and a 0.31.9 AV in sub_82AB7250, same caller chain) ---
// The getter's sibling: the same +24 team source, then (unless u8[u32[0x83BD72A0] + 88] is set)
// stores the team in the side table (sub_82FC9240's u32[12 + side]) and calls the source's +16 with
// (side, team), with no null check. Without a source the +16 call is skipped (nothing to tell); the
// table store and the tail (the "changed" flag u8[0x83BDE264]) still run. Native, instruction for
// instruction, so +24 (not a plain getter, see above) runs once. NHL_TEAM_SOURCE_GUARD=0 runs the
// original; NHL_TEST_NULL_TEAM_SETTER=<n> (rig): the n-th call sees no source.
REX_EXTERN(__imp__sub_82AB7250);
extern "C" REX_FUNC(sub_82AB7250) {
  static const bool guard = !Env("NHL_TEAM_SOURCE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_NULL_TEAM_SETTER"); return v ? std::atoi(v) : 0; }();
  static std::atomic<int> calls{0};
  const int n = calls.fetch_add(1) + 1;
  if (n == 1)
    REXLOG_INFO("[null-guard] team-for-side setter first called (side {}, team {}, from {:08X})", ctx.r4.s32,
                ctx.r5.s32, uint32_t(ctx.lr));
  if (!guard) {
    __imp__sub_82AB7250(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 112);
  c.r31.u64 = ctx.r4.u64;  // the side
  c.r30.u64 = ctx.r5.u64;  // the team
  sub_829C3B58(c, base);
  const uint32_t source = CallVirtual(c, base, 24);  // r29
  c.r29.u64 = source;
  if (!REX_LOAD_U8(REX_LOAD_U32(0x83BD72A0) + 88)) {
    sub_833E53B8(c, base);
    if (c.r3.u32 & 0xFF) {
      sub_82FC9240(c, base);
      if (c.r3.u32) REX_STORE_U32(c.r3.u32 + ((c.r31.u32 + 12) << 2), c.r30.u32);
    }
    const bool injected = test > 0 && n == test;
    if (injected || !source || !REX_LOAD_U32(source) || !REX_LOAD_U32(REX_LOAD_U32(source) + 16)) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 8)
        REXLOG_WARN("[null-guard] team-for-side setter (side {}, team {}, from {:08X}): no team source {:08X}{}; "
                    "not told",
                    c.r31.s32, c.r30.s32, uint32_t(ctx.lr), injected ? 0u : source, injected ? " (test)" : "");
    } else {
      c.r3.u64 = source;
      c.r4.u64 = c.r31.u64;
      c.r5.u64 = c.r30.u64;
      CallVirtual(c, base, 16);
    }
  }
  // The tail: any of three front-end states sets the "changed" flag.
  bool changed = false;
  for (auto check : {sub_82986CC8, sub_82986D18, sub_8297C848}) {
    c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(0x83BCE468));
    check(c, base);
    if ((changed = (c.r3.u32 & 0xFF) != 0)) break;
  }
  if (changed) REX_STORE_U8(0x83BDE264, 1);
  ctx.r3.u64 = c.r3.u64;
}

// --- A list's last element (offline 32-team league menus, 0.30.0: koi) ---
// sub_827992A8(list), a list container's vtable +56: the first node at list +4, each node's next at
// node +4; answers the last node's +12, or 0 when the list is empty. A container iterator calls it
// (sub_8279ECD8's bctrl 0x8279F0B4) and already handles 0 (its status 21). One report read a node's
// next of 01000000, unmapped memory, so the list had been overwritten or freed: an access violation
// reading guest 01000004. A link into unmapped memory now ends the walk with 0 and logs the list and
// the link (to find who corrupts it); readable links cost one VirtualQuery per memory region.
// NHL_LIST_GUARD=0 turns it off; NHL_TEST_BAD_LIST_LINK=<n> (rig): the n-th walk from that iterator
// (return 0x8279F0B8) of a list with a node sees a link of 01000000.
REX_EXTERN(__imp__sub_827992A8);
extern "C" REX_FUNC(sub_827992A8) {
  static const bool guard = !Env("NHL_LIST_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_BAD_LIST_LINK"); return v ? std::atoi(v) : 0; }();
  if (!guard) {
    __imp__sub_827992A8(ctx, base);
    return;
  }
  // The last committed, readable host region this thread saw, kept across walks: this runs for every
  // list the game walks (menus walk many a frame), and a VirtualQuery per walk delayed the menus'
  // input. A region freed after it was seen would fault as before the guard, no worse.
  thread_local uintptr_t lo = 0, hi = 0;
  auto readable = [&](uint32_t guest) {
    const uintptr_t host = uintptr_t(base + guest + REX_PHYS_HOST_OFFSET(guest));
    if (host >= lo && host + 4 <= hi) return true;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(host), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
      return false;
    lo = uintptr_t(mbi.BaseAddress);
    hi = lo + mbi.RegionSize;
    return host + 4 <= hi;
  };
  const uint32_t list = ctx.r3.u32;
  {
    static std::atomic<bool> first{false};
    if (!first.exchange(true)) REXLOG_INFO("[null-guard] list last-element guard first walked a list (from {:08X})", uint32_t(ctx.lr));
  }
  if (!readable(list + 4)) {
    __imp__sub_827992A8(ctx, base);  // not a list we can vouch for: as before
    return;
  }
  uint32_t node = REX_LOAD_U32(list + 4);
  bool injected = false;
  if (uint32_t(ctx.lr) == 0x8279F0B8) {
    static std::atomic<bool> seen{false};
    if (!seen.exchange(true)) REXLOG_INFO("[null-guard] list last-element first asked by the container iterator (list {:08X})", list);
  }
  if (node && test > 0 && uint32_t(ctx.lr) == 0x8279F0B8) {  // the reports' caller, which handles 0
    static std::atomic<int> walks{0};
    injected = walks.fetch_add(1) + 1 == test;
  }
  int steps = 0;
  while (node) {
    uint32_t next = 0;
    const bool ok = !injected && (node & 3) == 0 && readable(node + 4);
    if (ok) next = REX_LOAD_U32(node + 4);
    const bool bad_next = injected || (ok && next && ((next & 3) || !readable(next + 4)));
    if (!ok || bad_next) {
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 8)
        REXLOG_WARN("[null-guard] list {:08X} (vtable {:08X}, from {:08X}): node {} {:08X} links to {:08X}, unmapped{}; "
                    "answered no last element",
                    list, REX_LOAD_U32(list), uint32_t(ctx.lr), steps, node, injected ? 0x01000000u : next,
                    injected ? " (test)" : "");
      ctx.r3.u64 = 0;
      return;
    }
    if (!next) break;
    node = next;
    ++steps;
  }
  ctx.r10.u64 = node;
  ctx.r11.u64 = 0;
  ctx.r3.u64 = node ? node + 12 : 0;
}

// --- A player type past its name table (custom roster, 0.31.0: GerardS0406 x2) ---
// sub_829D2918(this, r4, r5, r6) shows a player's type ("Sniper", "Standup", ...): this->vfn 464 is the
// type, this->vfn 256(r4) says goalie; the name is read from the goalie table (0x8204395C, 12-byte rows,
// 3 types) or the skater table (0x82043880, 20-byte rows, 11 types, 0 = none) at +4 and handed to the
// front end (sub_82941880's vfn 28, r4 = r5, r5 = name, r6, r7 = 1), which hashes it as a string
// (sub_827B6708). There is no range check: a roster save with a skater of type 53 read row 53, past the
// table, the float 10.0 (0x41200000) as the name: an access violation reading guest 41200000 just after
// the roster loaded ("[bagm32] team 20 has 45 players", a heavily edited roster). A type past its table
// now shows as type 0 (skater: no name; goalie: Standup), logged once per type.
// The function is done here instruction for instruction (its 128-byte frame) with the check added.
// NHL_PLAYER_TYPE_GUARD=0 runs the original; NHL_TEST_PLAYER_TYPE=<n> (rig) makes every type read n
// (with the guard off too: the check is left out, so the original fault shows).
REX_EXTERN(__imp__sub_829D2918);
extern "C" REX_FUNC(sub_829D2918) {
  static const bool guard = !Env("NHL_PLAYER_TYPE_GUARD", '0');
  static const int test = [] { const char* v = std::getenv("NHL_TEST_PLAYER_TYPE"); return v ? std::atoi(v) : -1; }();
  if (!guard && test < 0) {
    __imp__sub_829D2918(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 128);
  c.r28.u64 = ctx.r3.u64;
  c.r27.u64 = ctx.r4.u64;
  c.r31.u64 = ctx.r5.u64;
  c.r30.u64 = ctx.r6.u64;
  uint32_t type = CallVirtual(c, base, 464);
  if (test >= 0) type = uint32_t(test);
  c.r29.u64 = type;
  c.r3.u64 = c.r28.u64;
  c.r4.u64 = c.r27.u64;
  const bool goalie = CallVirtual(c, base, 256) & 0xFF;
  sub_82941880(c, base);
  const uint32_t count = goalie ? 3 : 11, stride = goalie ? 12 : 20;
  const uint32_t table = goalie ? 0x82043880 + 220 + 4 : 0x82043880 + 4;
  if (guard && type >= count) {
    static std::mutex m;
    static std::set<uint64_t> seen;
    std::lock_guard lock(m);
    if (seen.insert((uint64_t(goalie) << 32) | type).second && seen.size() <= 16)
      REXLOG_WARN("[null-guard] player type {} past the {} table ({} types, from {:08X}): shown as type 0", type,
                  goalie ? "goalie" : "skater", count, uint32_t(ctx.lr));
    type = 0;
  }
  c.r4.u64 = c.r31.u64;
  c.r5.u64 = REX_LOAD_U32(table + type * stride);
  c.r6.u64 = c.r30.u64;
  c.r7.u64 = 1;
  ctx.r3.u64 = CallVirtual(c, base, 28);
}
