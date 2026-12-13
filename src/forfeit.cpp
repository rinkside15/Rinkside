#include "src/forfeit.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <vector>

#include <rex/logging.h>

#include "src/chat.h"
#include "src/live_score.h"

namespace nhl::forfeit {
namespace {

using Clock = std::chrono::steady_clock;
constexpr int kMinDeficit = 3, kMinPeriod = 2;

std::mutex g_mutex;
bool g_connected = false, g_team_game = false;
bool g_active = false;
std::string g_starter;
int g_yes = 0, g_needed = 0, g_seconds = 0, g_mine = 0;
Clock::time_point g_vote_at{};
std::string g_notice;
bool g_notice_passed = false, g_notice_won = false, g_has_notice = false;
Clock::time_point g_notice_at{};
std::deque<std::string> g_outgoing;
int g_side = -1;           // this copy's side in the match (0 home, 1 away), -1 unknown
bool g_side_sent = false;  // told Blaze in this game
// The last scoreboard seen in this game: it hides in intermissions, replays and the pause menu.
std::optional<live_score::Board> g_board;

bool Env(const char* name) {
  const char* v = std::getenv(name);
  return v && *v && *v != '0';
}

bool Same(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y));
         });
}

std::vector<std::string> Split(std::string_view text) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    const size_t tab = text.find('\t', start);
    parts.emplace_back(text.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start));
    if (tab == std::string_view::npos) break;
    start = tab + 1;
  }
  return parts;
}

int Number(const std::string& s) { return std::atoi(s.c_str()); }

// "1st" 1, "2nd" 2, "3rd" 3, "OT" / "2OT" 4, "SO" 5; 0 for anything else ("Final"). The 1st period's
// clock at zero (its end, before the intermission) counts as the 2nd.
int PeriodNumber(const live_score::Board& b) {
  const std::string& p = b.period;
  if (p.find("OT") != std::string::npos || p.find("ot") != std::string::npos) return 4;
  if (Same(p, "SO")) return 5;
  if (p.empty() || !std::isdigit(uint8_t(p[0]))) return 0;
  const int n = p[0] - '0';
  const bool clock_out = b.clock == "0:00" || b.clock == "00:00" || b.clock == "0.0";
  return n == 1 && clock_out ? 2 : n;
}

// NHL_FORFEIT_AUTO=yes|no[:seconds]: 1 yes, 2 no, 0 off.
struct Auto {
  int vote = 0;
  int delay = 0;
};
const Auto& AutoSetting() {
  static const Auto a = [] {
    Auto r;
    const char* e = std::getenv("NHL_FORFEIT_AUTO");
    if (!e) return r;
    const std::string_view v(e);
    const std::string_view what = v.substr(0, v.find(':'));
    r.vote = Same(what, "yes") ? 1 : Same(what, "no") ? 2 : 0;
    if (const size_t colon = v.find(':'); colon != std::string_view::npos)
      r.delay = std::atoi(std::string(v.substr(colon + 1)).c_str());
    return r;
  }();
  return a;
}
bool g_auto_pending = false;
Clock::time_point g_auto_due{};

// Under g_mutex. The claim the server checks: own score, the other side's, the period.
struct Claim {
  int own = 0, other = 0, period = 0;
};
std::string WhyNot(Claim* claim) {
  if (!g_team_game) return "";
  if (Env("NHL_FORFEIT_TEST")) {
    if (claim) *claim = {0, kMinDeficit, kMinPeriod};
    return {};
  }
  if (g_side < 0 || !g_board) return "Forfeit opens once the match has started.";
  const Claim c{g_side == 0 ? g_board->home_score : g_board->away_score,
                g_side == 0 ? g_board->away_score : g_board->home_score, PeriodNumber(*g_board)};
  if (c.period < kMinPeriod) return "You can forfeit from the 2nd period on.";
  if (c.other - c.own < kMinDeficit) return "You can forfeit only when your team trails by 3 or more goals.";
  if (claim) *claim = c;
  return {};
}

void Queue(std::string line) {
  if (g_outgoing.size() < 8) g_outgoing.push_back(std::move(line));
}

void Notice(std::string text, bool passed, bool won) {
  g_notice = std::move(text);
  g_notice_passed = passed;
  g_notice_won = won;
  g_notice_at = Clock::now();
  g_has_notice = true;
}

// A line in the chat's game room, from "RinkSide" (outside g_mutex: chat has its own lock).
void Say(const std::string& text) { nhl::chat::Received("RinkSide", text); }

}  // namespace

void SetGame(bool connected, bool team_game) {
  std::lock_guard lock(g_mutex);
  if (connected == g_connected && team_game == g_team_game) return;
  g_connected = connected;
  g_team_game = connected && team_game;
  g_side_sent = false;
  if (!connected) {
    g_side = -1;
    g_board.reset();
  }
  if (!g_team_game) {
    g_active = false;
    g_outgoing.clear();
  }
  // The result card stays up after the game is gone.
}

State Get() {
  std::lock_guard lock(g_mutex);
  State s;
  s.available = g_team_game;
  if (g_team_game) {
    if (auto shown = live_score::Shown()) g_board = shown;
    s.why_not = WhyNot(nullptr);
    s.allowed = s.why_not.empty() && !g_active;
  }
  if (g_active && g_team_game) {
    const int elapsed = int(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - g_vote_at).count());
    s.seconds = std::max(0, g_seconds - elapsed);
    // The server ends a vote at 30 s; a lost "failed" line must not leave the panel up.
    if (elapsed > g_seconds + 5) g_active = false;
  }
  s.active = g_active && g_team_game;
  s.starter = g_starter;
  s.yes = g_yes;
  s.needed = g_needed;
  s.mine = g_mine;
  if (g_has_notice) {
    s.notice = g_notice;
    s.notice_passed = g_notice_passed;
    s.notice_won = g_notice_won;
    s.notice_age = std::chrono::duration<double>(Clock::now() - g_notice_at).count();
  }
  return s;
}

void SetSide(int side) {
  std::lock_guard lock(g_mutex);
  g_side = side == 0 || side == 1 ? side : -1;
  g_side_sent = false;
}

void Start() {
  std::string say;
  {
    std::lock_guard lock(g_mutex);
    if (!g_team_game) {
      say = "Forfeit is only in team games (Team Play, EASHL).";
    } else if (g_active) {
      say = "A forfeit vote is already going on.";
    } else {
      if (auto shown = live_score::Shown()) g_board = shown;
      Claim c;
      say = WhyNot(&c);
      if (say.empty()) {
        REXLOG_INFO("[forfeit] starting a vote ({}-{}, period {})", c.own, c.other, c.period);
        Queue("start\t" + std::to_string(c.own) + "\t" + std::to_string(c.other) + "\t" + std::to_string(c.period));
      }
    }
  }
  if (!say.empty()) Say(say);
}

bool Vote(bool yes) {
  std::lock_guard lock(g_mutex);
  if (!g_team_game || !g_active || g_mine) return false;
  g_mine = yes ? 1 : 2;
  REXLOG_INFO("[forfeit] voted {}", yes ? "yes" : "no");
  Queue(yes ? "yes" : "no");
  return true;
}

bool ChatCommand(std::string_view line) {
  while (!line.empty() && line.back() == ' ') line.remove_suffix(1);
  if (!Same(line, "/forfeit") && !Same(line, "/ff")) return false;
  Start();
  return true;
}

std::optional<std::string> TakeOutgoing() {
  std::lock_guard lock(g_mutex);
  if (g_team_game) {
    if (auto shown = live_score::Shown()) g_board = shown;
  }
  if (g_auto_pending && Clock::now() >= g_auto_due) {
    g_auto_pending = false;
    if (g_active && !g_mine) {
      g_mine = AutoSetting().vote;
      REXLOG_INFO("[forfeit] voted {} (NHL_FORFEIT_AUTO)", g_mine == 1 ? "yes" : "no");
      Queue(g_mine == 1 ? "yes" : "no");
    }
  }
  if (g_team_game && g_side >= 0 && !g_side_sent) {
    g_side_sent = true;
    return "side\t" + std::to_string(g_side);
  }
  if (g_outgoing.empty()) return std::nullopt;
  std::string line = std::move(g_outgoing.front());
  g_outgoing.pop_front();
  return line;
}

void Received(std::string_view text) {
  const std::vector<std::string> p = Split(text);
  std::string say;
  {
    std::lock_guard lock(g_mutex);
    if (p[0] == "vote" && p.size() >= 6) {
      const bool fresh = !g_active;
      g_active = true;
      g_starter = p[1];
      g_yes = Number(p[2]);
      g_needed = Number(p[3]);
      g_seconds = Number(p[4]);
      // An update the server sent before our ballot reached it must not undo the ballot on screen.
      if (const int mine = Number(p[5]); mine || fresh) g_mine = mine;
      g_vote_at = Clock::now();
      if (fresh) {
        REXLOG_INFO("[forfeit] {} started a forfeit vote", g_starter);
        say = g_starter + " started a vote to forfeit. F8 accept, F9 decline.";
        if (!g_mine && AutoSetting().vote) {
          g_auto_pending = true;  // sent from TakeOutgoing (the network pump)
          g_auto_due = Clock::now() + std::chrono::seconds(AutoSetting().delay);
        }
      }
    } else if (p[0] == "passed" && p.size() >= 3) {
      g_active = false;
      const int losing = Number(p[1]);
      const bool lost = g_side >= 0 && g_side == losing;
      const bool won = g_side >= 0 && g_side != losing;
      REXLOG_INFO("[forfeit] side {} forfeited (this player's side {}: {})", losing, g_side,
                  lost ? "lost" : won ? "won" : "unknown");
      Notice(lost ? "Your team forfeited. The loss is recorded." : won ? "The other team forfeited. You win."
                                                                       : "A team forfeited the match.",
             true, won);
      say = lost ? "Your team forfeited the match." : "The other team forfeited the match.";
    } else if (p[0] == "failed" && p.size() >= 2) {
      g_active = false;
      REXLOG_INFO("[forfeit] vote failed: {}", p[1]);
      Notice("Forfeit vote failed: " + p[1] + ".", false, false);
      say = "The forfeit vote failed: " + p[1] + ".";
    } else if (p[0] == "refused" && p.size() >= 2) {
      REXLOG_INFO("[forfeit] refused: {}", p[1]);
      say = p[1];
    }
  }
  if (!say.empty()) Say(say);
}

}  // namespace nhl::forfeit
