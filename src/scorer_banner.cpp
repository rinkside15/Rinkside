// EASHL scorer banner state (src/scorer_banner.h).

#include "src/scorer_banner.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/name_tags.h"
#include "src/online/online.h"

REX_EXTERN(__imp__sub_83408820);
REX_EXTERN(__imp__sub_833BC458);

namespace nhl::scorer_banner {
namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
std::optional<Banner> g_latest;
uint64_t g_serial = 0;
std::unordered_map<std::string, int> g_goals_this_game;  // by lowercased gamertag
// Lines fetched this game, by lowercased gamertag: the banner shows at once with them.
std::unordered_map<std::string, name_tags::OtpLine> g_lines;
std::unordered_set<std::string> g_fetching;  // lowercased gamertags whose line was asked for
// Gamertags on the ice this game: by their key (Comparable), the gamertag as written.
std::unordered_map<std::string, std::string> g_on_ice;
// The gamertag on each global player's indicator (team * 20 + roster index), "" none seen.
std::string g_player_tag[40];
bool g_was_team_play = false;
// The last goal the sim reported, so a goal handled twice (a resync) shows one banner.
uint32_t g_last_scorer = 0;
Clock::time_point g_last_goal_at;

bool AnyMode() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_SCORER_BANNER_ANYMODE");
    return v && *v && *v != '0';
  }();
  return on;
}

// A name to compare: upper case, no spaces.
std::string Comparable(const std::string& s) {
  std::string out;
  for (unsigned char c : s)
    if (!std::isspace(c)) out += char(std::toupper(c));
  return out;
}

std::string Key(std::string s) {
  for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Fills the banner's career line: the server counts finished games, so this game's goals go on top.
void SetLine(Banner& b, const name_tags::OtpLine& line) {
  b.games = line.games;
  b.goals = line.goals >= 0 ? line.goals + b.goals_this_game : -1;
  b.assists = line.assists;
  b.points = line.points + b.goals_this_game;
}

// Asks the match server for a gamertag's career line once per game, in the background. A banner
// already up for that player gets it when it comes in. Call with g_mutex held.
void FetchLocked(const std::string& gamertag) {
  const std::string key = Key(gamertag);
  if (g_lines.count(key) || !g_fetching.insert(key).second) return;
  std::thread([gamertag, key] {
    const auto line = name_tags::FetchOtpLine(gamertag, 5000);
    std::lock_guard lock(g_mutex);
    g_fetching.erase(key);
    if (!line) return;
    g_lines[key] = *line;
    if (g_latest && Key(g_latest->gamertag) == key && g_latest->games < 0) {
      SetLine(*g_latest, *line);
      ++g_latest->revision;
      REXLOG_INFO("[scorer-banner] {} career line in: G {} A {} PTS {} GP {}", gamertag, g_latest->goals,
                  g_latest->assists, g_latest->points, g_latest->games);
    }
  }).detach();
}

void StartTest() {
  const char* name = std::getenv("NHL_SCORER_BANNER_TEST");
  if (!name || !*name) return;
  std::thread([tag = std::string(name)] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::seconds(20));
      OnGoal(tag);
    }
  }).detach();
}

// A new EASHL game: per-game goal counts and lines start again. The UI thread notices the mode
// change (OnTextLaid), the sim's goal hook checks too, whichever comes first.
void CheckGameStart() {
  const bool team_play = nhl::online::TeamPlayGame();
  bool start = false;
  {
    std::lock_guard lock(g_mutex);
    if (team_play != g_was_team_play) {
      g_was_team_play = team_play;
      start = team_play;
    }
  }
  if (start) OnGameStart();
}

// ---- The goal, from the simulation ----
//
// sub_83408820 is the game's goal handler: the moment the puck goes in, it adds the goal to the
// teams' stats (goals for / against, the period's goals) and the players'. It finds the goal's
// event with sub_833BC458(events, &type, 0), type 34; the event holds the scorer's player object at
// +48 (in that: +48 his team, 0 home / 1 away; +57 his global index, team * 20 + roster index, into
// the 40 players at 0x83C1D278). The game's goal overlay ("NAME (N)" over "1:16   Even
// Strength Goal") comes 5 to 9 s later, after the celebration, and not at all when the
// presentation is skipped: the banner used to wait for it.
constexpr uint32_t kGoalEventType = 34;
constexpr uint32_t kGameData = 0x83BFE99C;  // +0x68 + 4 * team: the team's lineup (src/overtime.cpp)
thread_local bool t_in_goal = false;
thread_local bool t_goal_seen = false;

// Whether the player with roster index `roster` of `team` is a human's: the lineup holds each
// human to a roster player (src/overtime.cpp TeamPlayHumans).
bool HumansPlayer(uint8_t* base, int team, int roster) {
  if (team != 0 && team != 1) return false;
  const uint32_t gd = REX_LOAD_U32(kGameData);
  const uint32_t lineup = gd ? REX_LOAD_U32(gd + 0x68 + 4 * uint32_t(team)) : 0;
  for (uint32_t entry = 0; lineup && entry < 6; ++entry) {
    const uint32_t at = lineup + 48 * entry;
    if (REX_LOAD_U32(at) == 0xFFFFFFFFu) continue;
    if (int32_t(REX_LOAD_U32(at + 0x28)) == roster % 20) return true;
  }
  return false;
}

void OnSimGoal(uint8_t* base, uint32_t scorer) {
  CheckGameStart();
  if (!Enabled() || (!nhl::online::TeamPlayGame() && !AnyMode())) return;
  const auto now = Clock::now();
  {
    std::lock_guard lock(g_mutex);
    if (scorer == g_last_scorer && now - g_last_goal_at < std::chrono::seconds(3)) return;
    g_last_scorer = scorer;
    g_last_goal_at = now;
  }
  const int team = int8_t(REX_LOAD_U8(scorer + 48));
  const int player = int8_t(REX_LOAD_U8(scorer + 57));  // the global player, team * 20 + roster index
  const bool human = HumansPlayer(base, team, player % 20);
  std::string gamertag;
  {
    std::lock_guard lock(g_mutex);
    if (player >= 0 && player < 40) gamertag = g_player_tag[player];  // the gamertag his indicator showed
  }
  // Offline tests (no gamertags): the player's number in the game.
  if (gamertag.empty() && AnyMode()) gamertag = "PLAYER " + std::to_string(player);
  REXLOG_INFO("[scorer-banner] goal: player {} (team {}{}) -> {}", player, team, human ? ", human" : "",
              gamertag.empty() ? std::string(human ? "human with no gamertag seen, no banner" : "CPU, no banner") : gamertag);
  if (!gamertag.empty()) OnGoal(gamertag);
}

}  // namespace

bool Enabled() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_SCORER_BANNER");
    if (v && std::strcmp(v, "0") == 0) return false;
    StartTest();
    return true;
  }();
  return on;
}

void OnGameStart() {
  std::lock_guard lock(g_mutex);
  g_goals_this_game.clear();
  g_lines.clear();
  g_on_ice.clear();
  for (auto& t : g_player_tag) t.clear();
  g_latest.reset();
}

void NoteGamertag(const std::string& gamertag, int player) {
  if (gamertag.empty()) return;
  std::lock_guard lock(g_mutex);
  if (player >= 0 && player < 40 && g_player_tag[player] != gamertag) {
    g_player_tag[player] = gamertag;
    REXLOG_INFO("[scorer-banner] player {} is {}", player, gamertag);
  }
  if (g_on_ice.size() >= 64 || !g_on_ice.emplace(Comparable(gamertag), gamertag).second) return;
  // Ask for the line now, so a goal's banner has it at once.
  if (g_was_team_play && Enabled()) FetchLocked(gamertag);
}

void OnTextLaid(const std::string& text, float font) {
  (void)text;
  (void)font;
  if (Enabled()) CheckGameStart();
}

void LogLineup(uint8_t* base) {
  // Each team's humans by the global player the lineup holds them to, once per change: the
  // indicator's player (NoteGamertag) should be one of them.
  static std::string last;
  std::string now;
  for (int team = 0; team < 2; ++team) {
    const uint32_t gd = REX_LOAD_U32(kGameData);
    const uint32_t lineup = gd ? REX_LOAD_U32(gd + 0x68 + 4 * uint32_t(team)) : 0;
    for (uint32_t entry = 0; lineup && entry < 6; ++entry) {
      const uint32_t at = lineup + 48 * entry;
      if (REX_LOAD_U32(at) == 0xFFFFFFFFu) continue;
      const int held = int32_t(REX_LOAD_U32(at + 0x28));
      if (held >= 0 && held < 20) now += " " + std::to_string(team * 20 + held);
    }
  }
  std::lock_guard lock(g_mutex);
  if (now == last) return;
  last = now;
  REXLOG_INFO("[scorer-banner] lineup humans:{}", now.empty() ? std::string(" none") : now);
}

void OnGoal(const std::string& gamertag) {
  if (!Enabled() || gamertag.empty()) return;
  std::lock_guard lock(g_mutex);
  const std::string key = Key(gamertag);
  Banner b;
  b.serial = ++g_serial;
  b.gamertag = gamertag;
  b.goals_this_game = ++g_goals_this_game[key];
  if (const auto it = g_lines.find(key); it != g_lines.end())
    SetLine(b, it->second);
  else
    FetchLocked(gamertag);  // the banner shows now; its numbers follow
  REXLOG_INFO("[scorer-banner] {} scored (goal {} this game): career G {} A {} PTS {} GP {}", gamertag,
              b.goals_this_game, b.goals, b.assists, b.points, b.games);
  g_latest = std::move(b);
}

std::optional<Banner> Latest() {
  std::lock_guard lock(g_mutex);
  return g_latest;
}

}  // namespace nhl::scorer_banner

// The goal handler, and inside it its lookup of the goal's event (OnSimGoal above).
extern "C" REX_FUNC(sub_833BC458) {
  const uint32_t type_ptr = ctx.r4.u32;
  const uint32_t type = type_ptr ? REX_LOAD_U32(type_ptr) : 0;
  __imp__sub_833BC458(ctx, base);
  using namespace nhl::scorer_banner;
  if (!t_in_goal || t_goal_seen || type != kGoalEventType || !ctx.r3.u32) return;
  t_goal_seen = true;
  const uint32_t scorer = REX_LOAD_U32(ctx.r3.u32 + 48);
  if (scorer >= 0x40000000u) OnSimGoal(base, scorer);
}

extern "C" REX_FUNC(sub_83408820) {
  using namespace nhl::scorer_banner;
  t_in_goal = true;
  t_goal_seen = false;
  __imp__sub_83408820(ctx, base);
  t_in_goal = false;
}
