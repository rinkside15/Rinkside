// EASHL scorer banner state (src/scorer_banner.h).

#include "src/scorer_banner.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

#include <rex/logging.h>

#include "src/name_tags.h"
#include "src/online/online.h"

namespace nhl::scorer_banner {
namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
std::optional<Banner> g_latest;
uint64_t g_serial = 0;
std::unordered_map<std::string, int> g_goals_this_game;  // by lowercased gamertag
// Lines fetched this game: a second goal by the same player needs no request.
std::unordered_map<std::string, name_tags::OtpLine> g_lines;
// Gamertags on the ice this game: by their key (Comparable), the gamertag as written.
std::unordered_map<std::string, std::string> g_on_ice;
bool g_was_team_play = false;

// The detector: the last big name the goal overlay laid out, and the last goal shown.
struct {
  std::string name;
  Clock::time_point at;
  std::string goal_key;
  Clock::time_point goal_at;
} g_detect;

bool AnyMode() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_SCORER_BANNER_ANYMODE");
    return v && *v && *v != '0';
  }();
  return on;
}

// A name as the overlay prints it: upper case, no spaces.
std::string Comparable(const std::string& s) {
  std::string out;
  for (unsigned char c : s)
    if (!std::isspace(c)) out += char(std::toupper(c));
  return out;
}

// "DOBSON (1)" -> "DOBSON": the overlay's scorer line, the game count in brackets.
std::optional<std::string> ScorerLine(const std::string& t) {
  const auto open = t.rfind(" (");
  if (open == std::string::npos || open == 0 || t.back() != ')' || t.size() - open < 4) return {};
  for (size_t i = open + 2; i + 1 < t.size(); ++i)
    if (!std::isdigit(static_cast<unsigned char>(t[i]))) return {};
  return t.substr(0, open);
}

// "1:42   Even Strength Goal", "0:07   Power Play Goal", "12:30   Empty Net Goal"...
bool GoalLine(const std::string& t) {
  return t.size() > 8 && std::isdigit(static_cast<unsigned char>(t[0])) && t.find(':') != std::string::npos &&
         t.size() >= 4 && t.compare(t.size() - 4, 4, "Goal") == 0;
}

std::string Key(std::string s) {
  for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

void Publish(const std::string& gamertag, const std::optional<name_tags::OtpLine>& line) {
  std::lock_guard lock(g_mutex);
  Banner b;
  b.serial = ++g_serial;
  b.gamertag = gamertag;
  b.goals_this_game = g_goals_this_game[Key(gamertag)];
  if (line) {
    // The server counts finished games: this game's goals go on top of them.
    b.games = line->games;
    b.goals = line->goals >= 0 ? line->goals + b.goals_this_game : -1;
    b.assists = line->assists;
    b.points = line->points + b.goals_this_game;
    g_lines[Key(gamertag)] = *line;
  }
  REXLOG_INFO("[scorer-banner] {} scored (goal {} this game): career G {} A {} PTS {} GP {}", gamertag,
              b.goals_this_game, b.goals, b.assists, b.points, b.games);
  g_latest = std::move(b);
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
  g_latest.reset();
}

void NoteGamertag(const std::string& gamertag) {
  if (gamertag.empty()) return;
  std::lock_guard lock(g_mutex);
  if (g_on_ice.size() < 64) g_on_ice.emplace(Comparable(gamertag), gamertag);
}

void OnTextLaid(const std::string& text, float font) {
  if (!Enabled() || text.empty()) return;
  const bool team_play = nhl::online::TeamPlayGame();
  if (team_play != g_was_team_play) {  // only the UI thread lays text out
    g_was_team_play = team_play;
    if (team_play) OnGameStart();
  }
  if (!team_play && !AnyMode()) return;
  const auto now = Clock::now();
  if (font >= 28.0f) {
    if (auto name = ScorerLine(text)) {
      g_detect.name = std::move(*name);
      g_detect.at = now;
    }
    return;
  }
  if (!GoalLine(text) || g_detect.name.empty() || now - g_detect.at > std::chrono::seconds(2)) return;
  // The overlay is laid out again (replays, a redraw): one banner per goal.
  if (text == g_detect.goal_key && now - g_detect.goal_at < std::chrono::seconds(90)) return;
  g_detect.goal_key = text;
  g_detect.goal_at = now;
  std::string scorer;
  {
    std::lock_guard lock(g_mutex);
    if (const auto it = g_on_ice.find(Comparable(g_detect.name)); it != g_on_ice.end()) scorer = it->second;
  }
  // This copy's own gamertag counts too (its indicator may be hidden).
  if (const char* me = std::getenv("NHL_PROFILE_NAME"); scorer.empty() && me && *me && Comparable(me) == Comparable(g_detect.name))
    scorer = me;
  if (scorer.empty() && AnyMode()) scorer = g_detect.name;
  REXLOG_INFO("[scorer-banner] goal: '{}' ({}) -> {}", g_detect.name, text,
              scorer.empty() ? std::string("not a gamertag on the ice, no banner") : scorer);
  if (!scorer.empty()) OnGoal(scorer);
}

void OnGoal(const std::string& gamertag) {
  if (!Enabled() || gamertag.empty()) return;
  std::optional<name_tags::OtpLine> cached;
  {
    std::lock_guard lock(g_mutex);
    ++g_goals_this_game[Key(gamertag)];
    if (const auto it = g_lines.find(Key(gamertag)); it != g_lines.end()) cached = it->second;
  }
  if (cached) return Publish(gamertag, cached);
  // The request may take a moment; the celebration lasts several seconds. Without an
  // answer in 1.5 s the banner shows the name alone.
  struct Wait {
    std::mutex m;
    bool shown = false;
  };
  auto wait = std::make_shared<Wait>();
  const auto show_once = [wait, gamertag](const std::optional<name_tags::OtpLine>& line) {
    std::lock_guard lock(wait->m);
    if (wait->shown) {
      if (line) {  // late: keep it for the next goal
        std::lock_guard g(g_mutex);
        g_lines[Key(gamertag)] = *line;
      }
      return;
    }
    wait->shown = true;
    Publish(gamertag, line);
  };
  std::thread([show_once, gamertag] { show_once(name_tags::FetchOtpLine(gamertag, 3000)); }).detach();
  std::thread([show_once] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    show_once(std::nullopt);
  }).detach();
}

std::optional<Banner> Latest() {
  std::lock_guard lock(g_mutex);
  return g_latest;
}

}  // namespace nhl::scorer_banner
