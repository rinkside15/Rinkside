#include "online/client/match/team_play_lines.h"
#include "shared/gameplay/skater_state.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/network/online.h"
#include "online/client/netplay/sim_pass.h"

REX_EXTERN(__imp__sub_833CCE18);

namespace nhl::team_play {
using nhl::skaters::Penalty;
using nhl::skaters::Trace;

// Online Team Play in a lobby session with Club Rules off (online/client/lobby/lobby_positions.cpp): every human
// who picked a position is in that position's lineup entry and held to one player (lineup +0x28, the
// team's roster index), whom the game gives the human's controller at each faceoff. The game changes
// lines with the NHL team's own four, held players included. Held to his first-line player for the whole game, a human watched from the
// bench while that line was off (player report, 2026-12-02); kept on every line instead, he played the
// whole game tired and sat out his own penalties in the box (player report, 2026-12-14). So a human
// plays his position on whatever line is out (FollowLines, after every A tick).
bool TeamPlayLines() { return !nhl::online::ThreeOnThree() && nhl::online::LobbySessionClubRules() == 0; }

namespace {

// The match's controllers (sub_834F20C0): 160 bytes each by id, +1 the id, +2 the player's index
// (team * 20 + roster, -1 none). A player's +0x22C is its controller's id (-1 none); the players by
// index are u32 [0x83C1D278 + 4 x index].
constexpr uint32_t kControllers = 0x83C86230;
constexpr uint32_t kPlayers = 0x83C1D278;
int8_t ControllerOf(uint8_t* base, uint32_t player) { return int8_t(REX_LOAD_U8(player + 0x22C)); }

// The roster index a line has at a slot (sub_833CCE18, unhooked), -1 none.
int LineSlot(const PPCContext& at, uint8_t* base, int team, int line, int slot) {
  PPCContext ctx = at;
  ctx.r3.u64 = uint64_t(team);
  ctx.r4.u64 = uint64_t(line);
  ctx.r5.u64 = uint64_t(slot);
  ctx.r6.u64 = 0;
  __imp__sub_833CCE18(ctx, base);
  return ctx.r3.s32 >= 0 ? ctx.r3.s32 % 20 : -1;
}

// The roster indices (0-19) of the team's skaters on the ice and out of the box: the team object's on-ice
// slots (+424: the goalie, then the skaters in no fixed order), which line changes rewrite; a boxed
// player can still have one.
std::vector<int> SkatersOn(uint8_t* base, int team) {
  std::vector<int> on;
  const uint32_t t = REX_LOAD_U32(0x83C1D26C + 4 * uint32_t(team));
  for (uint32_t k = 1; t && k < 7; ++k)
    if (const uint32_t p = REX_LOAD_U32(t + 424 + 4 * k)) {
      const int r = int8_t(REX_LOAD_U8(p + 57)) % 20;
      if (!REX_LOAD_U8(Penalty(team, r) + 2)) on.push_back(r);
    }
  return on;
}

// A held human whose player is off the ice (gone to the bench with his line, or to the box) takes the
// skater who plays his position for the team now: one on the ice that some line has at his slot (1 LD,
// 2 RD, 3 LW, 4 C, 5 RW), else (a penalty kill unit without his position) one on the ice at his end of
// the rink (a D for a D, a forward for a forward), else any. Nobody another human holds. Until one is
// on, nothing changes. Every copy runs this after the same A tick on the same state.
//
// The human's controller goes with the hold. The game gives it to the held player only at a faceoff
// (from the hold): when his player reaches the bench in a change on the fly (sub_833BFAB8), only a
// controller of the free kind (+3 255, switch to anyone) is given another player (sub_835242F8); a
// held human's is not, so he went on playing his player on the bench until the next whistle, then
// played the player the hold had moved to (player report, 2026-12-17). So each human's controller id
// is kept while his held player has it, and given to the new player by the game's own attach,
// sub_83521318(controller, player), which also takes it off the old player (sub_83513DD0). Its kind
// stays: sub_8351BAA8, which the game's handover sub_8340CF40 calls first, would make it free.
void FollowLines(PPCContext& at, uint8_t* base) {
  if (!TeamPlayLines()) return;
  const uint32_t gd = REX_LOAD_U32(0x83BFE99C);
  if (!gd) return;
  constexpr int kEntrySlot[5] = {4, 5, 3, 2, 1};  // lineup entries C, RW, LW, RD, LD
  static int8_t controller_of[2][5] = {{-1, -1, -1, -1, -1}, {-1, -1, -1, -1, -1}};  // by team, entry
  if (Trace()) {  // who plays whom, on a change: the rig checks the humans play the players they follow to
    std::string text;
    for (uint32_t i = 0; i < 40; ++i)
      if (const uint32_t p = REX_LOAD_U32(kPlayers + 4 * i); p && ControllerOf(base, p) >= 0)
        text += fmt::format(" t{}r{}=c{:X}", i / 20, i % 20, ControllerOf(base, p));
    static std::string last;
    if (text != last) REXLOG_INFO("[lines] controlled:{}", text.empty() ? " none" : text);
    last = text;
  }
  for (int team = 0; team < 2; ++team) {
    const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * uint32_t(team));
    if (!lineup) continue;
    const std::vector<int> on = SkatersOn(base, team);
    if (on.size() < 3) continue;  // a stoppage between lines, or no match
    auto is_on = [&](int r) { return std::find(on.begin(), on.end(), r) != on.end(); };
    auto held_by_other = [&](int r, uint32_t self) {
      for (uint32_t e = 0; e < 5; ++e)
        if (e != self && REX_LOAD_U32(lineup + 48 * e) != 0xFFFFFFFFu &&
            int32_t(REX_LOAD_U32(lineup + 48 * e + 0x28)) == r)
          return true;
      return false;
    };
    for (uint32_t entry = 0; entry < 5; ++entry) {
      const uint32_t at_entry = lineup + 48 * entry;
      if (REX_LOAD_U32(at_entry) == 0xFFFFFFFFu) continue;
      const int held = int32_t(REX_LOAD_U32(at_entry + 0x28));
      if (held < 0 || held >= 20) continue;
      const uint32_t held_player = REX_LOAD_U32(kPlayers + 4 * uint32_t(team * 20 + held));
      if (held_player && ControllerOf(base, held_player) >= 0)
        controller_of[team][entry] = ControllerOf(base, held_player);
      if (is_on(held)) continue;
      const int slot = kEntrySlot[entry];
      int pick = -1, from_line = -1;
      for (int line = 0; line < 4 && pick < 0; ++line) {
        const int r = LineSlot(at, base, team, line, slot);
        if (r >= 0 && is_on(r) && !held_by_other(r, entry)) pick = r, from_line = line;
      }
      // the slot's end of the rink: a skater some line has at LD or RD is a defenceman
      auto defence = [&](int r) {
        for (int line = 0; line < 4; ++line)
          if (LineSlot(at, base, team, line, 1) == r || LineSlot(at, base, team, line, 2) == r) return true;
        return false;
      };
      for (int pass = 0; pass < 2 && pick < 0; ++pass)
        for (const int r : on)
          if (!held_by_other(r, entry) && (pass == 1 || defence(r) == (slot <= 2))) {
            pick = r;
            break;
          }
      if (pick < 0) continue;
      REX_STORE_U32(at_entry + 0x28, uint32_t(pick));
      // The controller: still on the old player (a boxed one keeps it) or dropped as he left the ice.
      const int8_t id = controller_of[team][entry];
      const uint32_t ctrl = id >= 0 ? kControllers + 160 * uint32_t(id) : 0;
      const int8_t ctrl_player = ctrl ? int8_t(REX_LOAD_U8(ctrl + 2)) : -1;
      const uint32_t new_player = REX_LOAD_U32(kPlayers + 4 * uint32_t(team * 20 + pick));
      const bool handover = ctrl && int8_t(REX_LOAD_U8(ctrl + 1)) == id && new_player &&
                            (ctrl_player < 0 || ctrl_player == team * 20 + held) && ControllerOf(base, new_player) < 0;
      if (handover) {
        PPCContext c = at;
        c.r3.u64 = ctrl;
        c.r4.u64 = new_player;
        sub_83521318(c, base);
      }
      const int8_t now = new_player ? ControllerOf(base, new_player) : -1;
      REXLOG_INFO("[lines] follow: team {} entry {} (owner {:08X}) held {} -> {} ({}), controller {}{}", team, entry,
                  REX_LOAD_U32(at_entry), held, pick, from_line >= 0 ? fmt::format("line {}", from_line) : "on the ice",
                  now >= 0 ? fmt::format("{:X}", now) : "none",
                  ctrl ? fmt::format(" (kind {}, had player {})", REX_LOAD_U8(ctrl + 3), ctrl_player) : "");
      if (now < 0 || now != id)
        REXLOG_WARN("[lines] follow: team {} held {} -> {}: controller {} not handed over (it has player {})", team,
                    held, pick, id, ctrl_player);
    }
  }
}

// NHL_TEST_LINE_CHANGE=<A ticks> (Club Rules off Team Play rig, tools/e2e/three_humans.ps1
// -ClubRulesOff): that often in live play, each held human's player comes off in a change on the fly.
// The game will not start one for the rig's idle pads (its decider puts the player on the ice back as
// the wanted one), so this asks for the next line's player at his slot as the line AI does
// (sub_833FF5C0(player, team * 6 + slot, slot)) and then does what the game does when a changing
// player reaches the bench (sub_833BFAB8 at 0x833C008C): his change mode ends (+192: +8 0, +12 1) and
// he leaves his on-ice place (sub_8341EFE8, the change table's on-ice entry cleared). The decider then
// puts the wanted player on. That arrival is where a human lost his player to the bench until the
// next whistle (player report, 2026-12-17).
static void TestLineChange(PPCContext& at, uint8_t* base) {
  static const int every = [] { const char* v = std::getenv("NHL_TEST_LINE_CHANGE"); return v ? std::atoi(v) : 0; }();
  static int ticks = 0;
  if (every <= 0 || !TeamPlayLines() || !ReadPlayState(base).live() || ++ticks % every) return;
  const uint32_t gd = REX_LOAD_U32(0x83BFE99C);
  if (!gd) return;
  constexpr uint32_t kTable = 0x83C87508;  // +216 wanted, +312 on the ice: u32 [12] by team * 6 + slot
  constexpr int kEntrySlot[5] = {4, 5, 3, 2, 1};  // lineup entries C, RW, LW, RD, LD
  for (int team = 0; team < 2; ++team) {
    const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * uint32_t(team));
    for (uint32_t entry = 0; lineup && entry < 5; ++entry) {
      if (REX_LOAD_U32(lineup + 48 * entry) == 0xFFFFFFFFu) continue;
      const int held = int32_t(REX_LOAD_U32(lineup + 48 * entry + 0x28));
      const int slot = kEntrySlot[entry];
      const uint32_t k = uint32_t(team * 6 + slot);
      const uint32_t player = REX_LOAD_U32(kTable + 312 + 4 * k);
      if (held < 0 || held >= 20 || !player || player != REX_LOAD_U32(kPlayers + 4 * uint32_t(team * 20 + held)))
        continue;  // his player is not at his slot now
      int line = -1;
      for (int l = 0; l < 4 && line < 0; ++l)
        if (LineSlot(at, base, team, l, slot) == held) line = l;
      const int next = LineSlot(at, base, team, (line + 1) % 3, slot);
      const uint32_t incoming = next >= 0 && next != held ? REX_LOAD_U32(kPlayers + 4 * uint32_t(team * 20 + next)) : 0;
      if (!incoming) continue;
      PPCContext c = at;
      c.r3.u64 = incoming;
      c.r4.u64 = k;
      c.r5.u64 = uint64_t(slot);
      sub_833FF5C0(c, base);
      const uint32_t mode = REX_LOAD_U32(player + 192);
      REX_STORE_U32(mode + 8, 0);
      REX_STORE_U8(mode + 12, 1);
      c = at;
      c.r3.u64 = player;
      sub_8341EFE8(c, base);
      REX_STORE_U32(kTable + 312 + 4 * k, 0);
      REXLOG_INFO("[lines] test: team {} roster {} reaches the bench in a change on the fly, roster {} wanted on", team,
                  held, next);
    }
  }
}

}  // namespace

void UpdateLines(PPCContext& ctx, uint8_t* base) {
  TestLineChange(ctx, base);
  FollowLines(ctx, base);
}
}  // namespace nhl::team_play
