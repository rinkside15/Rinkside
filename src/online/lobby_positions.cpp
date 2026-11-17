// Lobby Team Play sessions: every human starts the match at the position they picked.
//
// Players reported picking C (or any skater) in an EASHL lobby session and playing the goalie, and
// OTP Club Rules not holding anyone to a position. The side select (and Position Lock) record each
// player's pick, but the native lineup never takes it: a joining human gets the first free entry of
// their team's lineup (sub_829D8E90), so the humans of a team fill C, RW, LW, RD, LD, G in join
// order (a sixth is the goalie whatever they picked), each with no player of their own (+0x28 -1:
// "Any", any skater the game hands them). With the game's own Club Rules on, its native lobby
// exchange placed them; that exchange stays off in lobby sessions (src/online/match_rules.cpp: it
// crashed every match of 3 or more players), and nothing else did.
//
// Now, as each copy starts the game, the side select's start loop reports every user's pick (for
// each team, for each user: GetUserAtIndex -> GetPosition -> NPlayerStrategy.SetPositionLock; its
// traces "GetUserByAdaptorData: user = <name>", "NHLOTPUser::GetPosition: position: <n>",
// "nPlayerLib::setPositionLock" come through the Apt trace callback, src/diag_hooks.cpp, on every
// build). With Club Rules off (the only sessions placed here) Position Lock lists "Any" first and a
// pick is its row (Any 0, C 1 ... G 6), so it is read one lower (Any: no pick); taken as the position
// itself, every pick was played one row down (LD in goal, LW at RD, C at RW, Any at C).
// Every copy runs the same loop over the same arbitrated picks. Then, before the controller
// pass (sub_8313D6F0, setup state 3, once a match), each team's lineup puts each human with a pick
// in that position's entry and holds them to its player (+0x28), on every copy alike.
//
// Lineup: u32 [gd + 0x68 + 4 x team], gd = u32 [0x83BFE99C]; six 48-byte entries a team, the entry
// index the position (NHLOTPUser's C 0, RW 1, LW 2, RD 3, LD 4, G 5). An entry: +0 the owner
// (FFFFFFFF a CPU, 0 the local player, game index << 8 a remote one), +4 the gamertag, +0x28 the
// roster player the human is held to (C 1, RW 2, LW 0, RD 13, LD 12, G 18; -1 none).
// NHL_LOBBY_POSITIONS=0 turns it off (the lineup is still logged).

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

#include <fmt/format.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/online.h"

namespace {

constexpr uint32_t kGameData = 0x83BFE99C;
constexpr uint32_t kEntry = 48, kEntries = 6, kHeld = 0x28;
constexpr uint32_t kCpu = 0xFFFFFFFFu;
constexpr const char *kPositions[] = {"C", "RW", "LW", "RD", "LD", "G"};
constexpr int32_t kPositionPlayer[] = {1, 2, 0, 13, 12, 18};

std::mutex g_mutex;
std::map<std::string, int> g_picks;  // gamertag -> position, from the last start loop
std::string g_user;                  // the start loop's current user and position
int g_position = -1;

bool Enabled() {
  static const bool on = [] { const char *v = std::getenv("NHL_LOBBY_POSITIONS"); return !v || *v != '0'; }();
  return on;
}

std::string Name(uint8_t *base, uint32_t at) {
  std::string s;
  for (uint32_t i = 0; i < 24; ++i) {
    const char c = char(REX_LOAD_U8(at + i));
    if (!c) break;
    s += c;
  }
  return s;
}

std::string Humans(uint8_t *base, uint32_t lineup) {
  std::string humans;
  for (uint32_t e = 0; e < kEntries; ++e) {
    const uint32_t at = lineup + e * kEntry;
    const uint32_t owner = REX_LOAD_U32(at);
    if (owner == kCpu) continue;
    humans += fmt::format(" {}={}(owner {:X}, held to {})", kPositions[e], Name(base, at + 4), owner,
                          int32_t(REX_LOAD_U32(at + kHeld)));
  }
  return humans.empty() ? " no humans" : humans;
}

void LogLineups(uint8_t *base, const char *why) {
  const uint32_t gd = REX_LOAD_U32(kGameData);
  if (!gd) return;
  for (uint32_t team = 0; team < 2; ++team)
    if (const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * team))
      REXLOG_INFO("[lineup] {} team {}:{}", why, team, Humans(base, lineup));
}

// One team's lineup with every human who picked a position in that position's entry, held to its
// player. The others keep their entry when it is free, else take the first free one (CPU entries
// fill the rest in their order). Two humans with one position (never, the side select refuses it):
// the first keeps it.
void Place(uint8_t *base, uint32_t lineup, const std::map<std::string, int> &picks) {
  std::array<std::array<uint8_t, kEntry>, kEntries> was{}, now{};
  std::array<int, kEntries> to{};
  std::array<bool, kEntries> taken{};
  for (uint32_t e = 0; e < kEntries; ++e) {
    std::memcpy(was[e].data(), REX_RAW_ADDR(lineup + e * kEntry), kEntry);
    to[e] = -1;
  }
  auto human = [&](uint32_t e) { return REX_LOAD_U32(lineup + e * kEntry) != kCpu; };
  bool moved = false;
  for (uint32_t e = 0; e < kEntries; ++e) {
    if (!human(e)) continue;
    const auto pick = picks.find(Name(base, lineup + e * kEntry + 4));
    if (pick == picks.end() || pick->second < 0 || pick->second >= int(kEntries) || taken[pick->second]) continue;
    to[e] = pick->second;
    taken[pick->second] = true;
  }
  for (int pass = 0; pass < 2; ++pass)  // humans without a pick first, then the CPUs
    for (uint32_t e = 0; e < kEntries; ++e) {
      if (to[e] >= 0 || human(e) != (pass == 0)) continue;
      int t = taken[e] ? -1 : int(e);
      for (uint32_t f = 0; t < 0 && f < kEntries; ++f)
        if (!taken[f]) t = int(f);
      to[e] = t;
      taken[t] = true;
    }
  for (uint32_t e = 0; e < kEntries; ++e) {
    now[to[e]] = was[e];
    if (to[e] != int(e)) moved = true;
  }
  for (uint32_t e = 0; e < kEntries; ++e) {
    std::memcpy(REX_RAW_ADDR(lineup + e * kEntry), now[e].data(), kEntry);
    if (!human(e)) continue;
    const auto pick = picks.find(Name(base, lineup + e * kEntry + 4));
    if (pick == picks.end() || pick->second != int(e)) continue;
    if (int32_t(REX_LOAD_U32(lineup + e * kEntry + kHeld)) != kPositionPlayer[e]) moved = true;
    REX_STORE_U32(lineup + e * kEntry + kHeld, uint32_t(kPositionPlayer[e]));
  }
  if (moved) REXLOG_INFO("[lineup] picks placed:{}", Humans(base, lineup));
}

}  // namespace

namespace nhl::online {

void OnAptTrace(std::string_view text) {
  constexpr std::string_view kUser = "GetUserByAdaptorData: user = ", kPosition = "NHLOTPUser::GetPosition: position: ",
                             kLock = "nPlayerLib::setPositionLock", kStart = "::OnStartGameSuccess";
  std::lock_guard lock(g_mutex);
  if (auto at = text.find(kUser); at != std::string_view::npos) {
    g_user = std::string(text.substr(at + kUser.size()));
    g_position = -1;
  } else if (auto at = text.find(kPosition); at != std::string_view::npos) {
    g_position = std::atoi(std::string(text.substr(at + kPosition.size())).c_str());
  } else if (text.find(kLock) != std::string_view::npos) {
    // With Club Rules off the position lists start with "Any" (match_rules.cpp), and the pick is the
    // row in that list: Any 0, C 1 ... G 6 (rig: C, LW and LD picks read 1, 3 and 5, and were played
    // at RW, RD and G). With Club Rules on there is no Any row and the pick is the position itself.
    const bool any_row = nhl::online::LobbySessionClubRules() == 0;
    const int position = any_row && g_position >= 0 ? g_position - 1 : g_position;
    if (!g_user.empty()) g_picks[g_user] = position;
    REXLOG_INFO("[lineup] pick: {} {} (row {}{})", g_user,
                position >= 0 && position < int(kEntries) ? kPositions[position] : "none", g_position,
                any_row ? ", Any first" : "");
    g_user.clear();
    g_position = -1;
  } else if (text.find(kStart) != std::string_view::npos) {
    g_picks.clear();
  }
}

}  // namespace nhl::online

REX_EXTERN(__imp__sub_8313D6F0);
extern "C" REX_FUNC(sub_8313D6F0) {
  std::map<std::string, int> picks;
  {
    std::lock_guard lock(g_mutex);
    picks.swap(g_picks);
  }
  LogLineups(base, "start");
  const uint32_t gd = REX_LOAD_U32(kGameData);
  if (gd && Enabled() && nhl::online::LobbySessionClubRules() == 0 && !picks.empty())
    for (uint32_t team = 0; team < 2; ++team)
      if (const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * team)) Place(base, lineup, picks);
  __imp__sub_8313D6F0(ctx, base);
}

// The lineups the match plays with, at its first faceoff (src/online/c1_capture.cpp).
namespace nhl::online {
void LogLineup(uint8_t *base, const char *why) { LogLineups(base, why); }

// Logs both lineups when a human's entry, owner or held player changed since the last call (the
// EASHL lobby exchange and CreatedPlayer apply, src/online/observer_alias.cpp, call it around the
// game's own code): which native step holds whom.
void LogLineupChange(uint8_t *base, const char *why) {
  static std::string last;
  const uint32_t gd = REX_LOAD_U32(kGameData);
  if (!gd) return;
  std::string now;
  for (uint32_t team = 0; team < 2; ++team)
    if (const uint32_t lineup = REX_LOAD_U32(gd + 0x68 + 4 * team)) now += Humans(base, lineup) + "|";
  std::lock_guard lock(g_mutex);
  if (now == last) return;
  last = now;
  LogLineups(base, why);
}
}  // namespace nhl::online

// The roster player a lineup position plays: sub_83147D20(_, position, team data) returns a byte of
// the team data, by position G 0 +38086, LD 1 +38048, RD 2 +38049, LW 3 +38036, C 4 +38037, RW 5
// +38038 (rig: G 18, LD 12, RD 13, LW 0, C 1, RW 2; player logs: G 18 or 19). The EASHL CreatedPlayer
// apply (sub_832170E0) holds each human to it, in the lineup (+0x28) and in the player object (+108,
// sub_8313DC90). A player who picked G in a Club Rules on session (2026-11-16 log) got 0 there, the
// LW's player: his team played six skaters and no goalie, on every copy. Why the team's G byte or
// his position was wrong is not known yet. A G lookup from there that is not a goalie (18, 19) now
// answers 18, the starting goalie, on every copy alike (the same lookup on the same data).
// NHL_TEST_GOALIE_LOOKUP=0 (rig): every G lookup from there answers 0 first, as in that log.
REX_EXTERN(__imp__sub_83147D20);
extern "C" REX_FUNC(sub_83147D20) {
  const uint32_t lr = uint32_t(ctx.lr), position = ctx.r4.u32, team = ctx.r5.u32;
  __imp__sub_83147D20(ctx, base);
  if (lr < 0x832170E0 || lr >= 0x83217878 || !team) return;  // only sub_832170E0's (0x832173C8, 0x832175A0)
  constexpr uint32_t kG = 0;
  constexpr const char *kLookupPositions[] = {"G", "LD", "RD", "LW", "C", "RW"};
  static const char *test = std::getenv("NHL_TEST_GOALIE_LOOKUP");
  const int32_t was = int32_t(ctx.r3.u32);
  if (position == kG && test && *test) ctx.r3.u64 = uint64_t(int64_t(std::atoi(test)));
  int32_t held = int32_t(ctx.r3.u32);
  if (position == kG && held != 18 && held != 19 && Enabled()) {
    REXLOG_WARN("[lineup] G looked up to roster {} (team data {:08X}): held to 18, the starting goalie", held, team);
    held = 18;
    ctx.r3.u64 = uint64_t(int64_t(held));
  }
  REXLOG_INFO("[lineup] position {} -> roster {}{} (team data {:08X}, from {:08X})",
              position < kEntries ? kLookupPositions[position] : "?", held,
              held != was ? fmt::format(" (was {})", was) : "", team, lr);
}
