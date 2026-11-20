// Offline leagues with 32 teams (docs/bagm-32-teams.md): guards in the league simulation and Vegas as a
// saved league's human team.
//
// sub_829896A0(r3 = the simulation, r4) plays one event of a simulated game: it lists the positions
// (0 C, 1 LW, 2 RW, 3 LD, 4 RD) of the attacking side's players on the ice into five slots and
// sub_82A5C0E8 draws slots until it finds a filled one. A side with no skater at any of those
// positions has none filled and the draw never ends: the advance hangs on that day. Then the event
// is left out (as sub_8298A438's guard in gmc_fixes.cpp does for a side with nobody on the ice).

#include <algorithm>
#include <cstdint>

#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/gmc32.h"

namespace {
constexpr uint32_t kSide = 18092;       // the attacking side (0 / 1)
constexpr uint32_t kOnIce = 4509 * 4;   // players on the ice, a word per side
constexpr uint32_t kPlayers = 4491 * 4; // six player pointers per side; a player's position at +16
constexpr uint32_t kTeam = 200;         // a side's block (8740 bytes each) starts with its team key
}  // namespace

REX_EXTERN(__imp__sub_829896A0);
extern "C" REX_FUNC(sub_829896A0) {
  const uint32_t sim = ctx.r3.u32;
  const uint32_t side = REX_LOAD_U32(sim + kSide);
  if (side < 2) {
    const int32_t on_ice = int32_t(REX_LOAD_U32(sim + kOnIce + side * 4));
    bool any = false;
    for (int32_t i = 0; i < on_ice && i < 6 && !any; ++i) {
      const uint32_t player = REX_LOAD_U32(sim + kPlayers + (side * 6 + i) * 4);
      const int32_t position = player ? int32_t(REX_LOAD_U32(player + 16)) : -1;
      any = position >= 0 && position <= 4;
    }
    if (!any) {
      static int logged = 0;
      if (logged++ < 20)
        REXLOG_WARN("[bagm32] simulation: side {} (team {}) has no skater on the ice ({} players); event skipped",
                    side, REX_LOAD_U32(sim + kTeam + side * 8740), on_ice);
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_829896A0(ctx, base);
}

// sub_8298DF00(r3 = the simulation, ...) plays a round of a simulated shootout and answers whether it is
// still tied; sub_82997498 calls it again for as long as it is. The rounds are as many as the side with the
// fewer shooters has (a side's block +12, the shooters' numbers from +376), so a side with none ties every
// round and the advance never ends (seen with Coachella Valley, a farm club of the 32-team league, on 2
// October). Such a side gets the list the game itself gives a team without a shootout order
// (sub_82978D20): its players 0-17.
REX_EXTERN(__imp__sub_8298DF00);
extern "C" REX_FUNC(sub_8298DF00) {
  const uint32_t sim = ctx.r3.u32;
  for (uint32_t side = 0; side < 2; ++side) {
    const uint32_t block = sim + kTeam + side * 8740;
    if (int32_t(REX_LOAD_U32(block + 12)) > 0 || int32_t(REX_LOAD_U32(block + 4)) <= 0) continue;
    static int logged = 0;
    if (logged++ < 20)
      REXLOG_WARN("[bagm32] simulation: side {} (team {}) has no shootout shooters; it gets its players 0-17", side,
                  REX_LOAD_U32(block));
    for (uint32_t i = 0; i < 18; ++i) REX_STORE_U32(block + 376 + i * 4, i);
    REX_STORE_U32(block + 12, 18);
  }
  __imp__sub_8298DF00(ctx, base);
}

// sub_82A22190(r3 = the league states, r4 = id, r5 = out, r6, r7, r8) reads a league state. A league keeps its
// human teams as a bit per team key in state 3 (Puck Peak's notes: 0x2715c8 / 0x2718bc write it, 0x271ae4 reads it
// back when a saved league loads), and the state's field has 31 bits: Vegas, key 31, comes back as 0 and a saved
// Vegas league had no human team. The table's layout is how every saved league is read, so it stays; when the
// mask reads 0 and the player's team (state 4) is Vegas, its bit is put back.
REX_EXTERN(__imp__sub_82A22190);
extern "C" REX_FUNC(sub_82A22190) {
  const uint64_t states = ctx.r3.u64, id = ctx.r4.u64, out = ctx.r5.u64, a = ctx.r6.u64, b = ctx.r7.u64,
                 c = ctx.r8.u64;
  __imp__sub_82A22190(ctx, base);
  if (id != 3 || !nhl_gmc32 || !nhl_gmc32_offline || !uint32_t(out) || !(ctx.r3.u32 & 0xFF)) return;
  if (REX_LOAD_U32(uint32_t(out)) != 0) return;
  const uint64_t found = ctx.r3.u64;
  ctx.r3.u64 = states;
  ctx.r4.u64 = 4;
  ctx.r5.u64 = out;
  ctx.r6.u64 = a;
  ctx.r7.u64 = b;
  ctx.r8.u64 = c;
  __imp__sub_82A22190(ctx, base);
  const bool vegas = (ctx.r3.u32 & 0xFF) && int32_t(REX_LOAD_U32(uint32_t(out))) == 31;
  REX_STORE_U32(uint32_t(out), vegas ? 0x80000000u : 0u);
  if (vegas) REXLOG_INFO("[bagm32] Vegas is the human team: its bit of the human teams' mask put back");
  ctx.r3.u64 = found;
}

// sub_82B218E0 makes a league's next season's calendar: the roster's calendar of every later season is loaded
// (28 bytes a game, home key +8, away +12), then each team is moved to its place by a map of the league's teams.
// A game of a team past the league's count keeps its key. The 32-team roster's calendar has Seattle and Vegas
// (places 30 / 31; in the AHL's, Coachella Valley and Henderson): in a league saved with 30 teams those keys are
// other clubs (30 / 31 the first AHL clubs, and a home team past the count is read as the All-Star game). Such
// a league plays the rest of the 2026-27 calendar, the 30 teams' games.
extern "C" uint32_t nhl_bagm32_calendar(uint8_t* base, uint32_t games, uint32_t count, int32_t first) {
  if (nhl_gmc32 || !nhl_gmc32_roster_ready() || !games) return count;
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t g = games + i * 28;
    const int32_t home = int32_t(REX_LOAD_U32(g + 8)) - first, away = int32_t(REX_LOAD_U32(g + 12)) - first;
    if (home == 30 || home == 31 || away == 30 || away == 31) continue;
    if (kept != i)
      for (uint32_t w = 0; w < 28; w += 4) REX_STORE_U32(games + kept * 28 + w, REX_LOAD_U32(g + w));
    ++kept;
  }
  if (kept != count)
    REXLOG_INFO("[bagm32] a 30-team league's next calendar: {} of {} games kept (the 30 teams')", kept, count);
  return kept;
}

// sub_82B3B528(r3 = a league's farm set-up, r4, r5 = kind, r6 = &count, ...) adds `count` players to a farm club:
// free agents first, then new players it makes one at a time. sub_82B3EDC0 works the count out from its NHL
// club's roster numbers; in a 32-team Be a CHL Pro career one of those came back unset (a WHL junior's career:
// counts of about 1.4 billion), and making that many players never ended ("Loading Be A Pro" for ever). A
// farm club never needs more than a roster: a count past 40 is taken as none.
REX_EXTERN(__imp__sub_82B3B528);
extern "C" REX_FUNC(sub_82B3B528) {
  const uint32_t count = ctx.r6.u32;
  if (count) {
    const int32_t n = int32_t(REX_LOAD_U32(count));
    if (n > 40) {
      static int logged = 0;
      if (logged++ < 20) REXLOG_WARN("[bagm32] a farm club was to get {} new players; none made", n);
      REX_STORE_U32(count, 0);
    }
  }
  __imp__sub_82B3B528(ctx, base);
}

// sub_82B94808(r3 = a league game's set-up, the team's block at r3+12) copies the team's players (list one: count
// +2272, ids +2072; list two: count +2476, ids +2276; room for 50 each) into 49 556-byte records on its stack, then
// hands them and the set-up's other team (r3+20) to sub_82A38538. With more than 49 players the copy ran up the
// stack: from the 51st it overwrote the set-up in sub_82B297D0's frame (r3+20 is record 50), so sub_82A38538
// read a "team" made of player data (crash reports 2026-11-13..20: sub_82A38538+0x14A, reads of guest 001C0D7D
// and other small addresses, while a league sims its day's games; teams past 40 players, see sub_82B55168 below).
// The copy takes the first 49; the counts are put back afterwards.
REX_EXTERN(__imp__sub_82B94808);
extern "C" REX_FUNC(sub_82B94808) {
  constexpr int32_t kRoom = 49;
  const uint32_t team = REX_LOAD_U32(ctx.r3.u32 + 12);
  int32_t n1 = 0, n2 = 0, c1 = 0, c2 = 0;
  bool clamped = false;
  if (team) {
    n1 = int32_t(REX_LOAD_U32(team + 2272));
    n2 = int32_t(REX_LOAD_U32(team + 2476));
    c1 = std::clamp(n1, 0, kRoom);
    c2 = std::clamp(n2, 0, kRoom - c1);
    if (c1 != n1 || c2 != n2) {
      clamped = true;
      static int logged = 0;
      if (logged++ < 20)
        REXLOG_WARN("[bagm32] a league game's team has {} + {} players; its game check takes the first {}", n1, n2,
                    kRoom);
      REX_STORE_U32(team + 2272, uint32_t(c1));
      REX_STORE_U32(team + 2476, uint32_t(c2));
    }
  }
  __imp__sub_82B94808(ctx, base);
  if (clamped) {
    // Put the real counts back unless the game changed them meanwhile.
    if (int32_t(REX_LOAD_U32(team + 2272)) == c1) REX_STORE_U32(team + 2272, uint32_t(n1));
    if (int32_t(REX_LOAD_U32(team + 2476)) == c2) REX_STORE_U32(team + 2476, uint32_t(n2));
  }
}

// sub_82B55168(r3 = a team being set up for a game; the team's block at r3+12) sorts the team's players into the
// lists a game is played with: a 76-byte record per player at +3756, skaters at +6796, goalies at +9836, and
// pointers / 71-byte records before them, each with room for 40 players. The count (a signed byte at +21) is
// what sub_82A24D20 / sub_82A34610 read from the league for the team, with no limit. A Be a CHL Pro career in a
// 32-team league had a team past 40 after its Entry Draft, and every load of the league (autosaves too) wrote
// past the block and crashed. The lists keep the first 40.
REX_EXTERN(__imp__sub_82B55168);
extern "C" REX_FUNC(sub_82B55168) {
  constexpr int8_t kRoom = 40;
  const uint32_t team = REX_LOAD_U32(ctx.r3.u32 + 12);
  if (team) {
    const int8_t n = int8_t(REX_LOAD_U8(team + 21));
    if (n > kRoom) {
      static int logged = 0;
      if (logged++ < 20)
        REXLOG_WARN("[bagm32] team {} has {} players; its game lists keep the first {}", REX_LOAD_U32(ctx.r3.u32),
                    n, kRoom);
      REX_STORE_U8(team + 21, uint8_t(kRoom));
    }
  }
  __imp__sub_82B55168(ctx, base);
}
