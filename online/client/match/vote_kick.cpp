#include "online/client/match/vote_kick.h"
#include "online/client/profile/account.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <vector>

#include <rex/logging.h>

#include "online/client/social/chat.h"

namespace nhl::vote_kick {
namespace {

using Clock = std::chrono::steady_clock;

std::mutex g_mutex;
bool g_connected = false, g_otp = false;
bool g_active = false;
std::string g_target, g_starter;
int g_yes = 0, g_needed = 0, g_seconds = 0, g_mine = 0;
Clock::time_point g_vote_at{};
std::string g_notice;
bool g_notice_is_me = false, g_notice_passed = false;
Clock::time_point g_notice_at{};
bool g_has_notice = false;
std::deque<std::string> g_outgoing;
int g_side = -1;           // this copy's side in the match, -1 unknown
bool g_side_sent = false;  // told Blaze in this game

// The account name, followed live (online/client/profile/account.h: a rename shows without a restart).
std::string LocalName() {
  std::string name = nhl::account::Username();
  return name.empty() ? std::string("") : name;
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

// NHL_VOTE_KICK_AUTO=yes|no[:seconds]: 1 yes, 2 no, 0 off; the ballot goes `AutoDelay()` s after
// the vote comes in (so a rig can capture the panel).
struct Auto {
  int vote = 0;
  int delay = 0;
};
const Auto& AutoVoteSetting() {
  static const Auto a = [] {
    Auto r;
    const char* e = std::getenv("NHL_VOTE_KICK_AUTO");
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
int AutoVote() { return AutoVoteSetting().vote; }
bool g_auto_pending = false;
Clock::time_point g_auto_due{};

// Under g_mutex.
void Queue(std::string line) {
  if (g_outgoing.size() < 8) g_outgoing.push_back(std::move(line));
}

void Notice(std::string text, bool me, bool passed) {
  g_notice = std::move(text);
  g_notice_is_me = me;
  g_notice_passed = passed;
  g_notice_at = Clock::now();
  g_has_notice = true;
}

// A line in the chat's game room, from "RinkSide" (outside g_mutex: chat has its own lock).
void Say(const std::string& text) { nhl::chat::Received("RinkSide", text); }

}  // namespace

void SetGame(bool connected, bool online_team_play) {
  std::lock_guard lock(g_mutex);
  if (connected == g_connected && online_team_play == g_otp) return;
  g_connected = connected;
  g_otp = connected && online_team_play;
  g_side_sent = false;           // (re)tell Blaze the side
  if (!connected) g_side = -1;  // a new game: no side until its match setup
  if (!g_otp) {
    g_active = false;
    g_outgoing.clear();
  }
  // The kicked player's "voted out" notice stays up after its game is gone.
}

State Get() {
  std::lock_guard lock(g_mutex);
  State s;
  s.available = g_otp;
  if (g_active && g_otp) {
    const int elapsed = int(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - g_vote_at).count());
    s.seconds = std::max(0, g_seconds - elapsed);
    // The server ends a vote at 30 s; a lost "failed" line must not leave the popup up.
    if (elapsed > g_seconds + 5) g_active = false;
  }
  s.active = g_active && g_otp;
  s.target = g_target;
  s.starter = g_starter;
  s.yes = g_yes;
  s.needed = g_needed;
  s.mine = g_mine == 3 ? 0 : g_mine;
  s.is_target = g_mine == 3;
  if (g_has_notice) {
    s.notice = g_notice;
    s.notice_is_me = g_notice_is_me;
    s.notice_passed = g_notice_passed;
    s.notice_age = std::chrono::duration<double>(Clock::now() - g_notice_at).count();
  }
  return s;
}

void SetSide(int side) {
  std::lock_guard lock(g_mutex);
  g_side = side == 0 || side == 1 ? side : -1;
  g_side_sent = false;
  REXLOG_INFO("[vote-kick] this player's side: {}", g_side);
}

void Start(std::string_view name) {
  std::string target(name);
  while (!target.empty() && std::isspace(uint8_t(target.back()))) target.pop_back();
  while (!target.empty() && std::isspace(uint8_t(target.front()))) target.erase(target.begin());
  if (target.empty() || target.size() > 32) return;
  {
    std::lock_guard lock(g_mutex);
    if (g_otp) {
      REXLOG_INFO("[vote-kick] starting a vote against {}", target);
      Queue("start\t" + target);
      return;
    }
  }
  Say("Vote kick is only in Online Team Play.");
}

void Vote(bool yes) {
  std::lock_guard lock(g_mutex);
  if (!g_otp || !g_active || g_mine) return;
  g_mine = yes ? 1 : 2;
  REXLOG_INFO("[vote-kick] voted {} on {}", yes ? "yes" : "no", g_target);
  Queue(yes ? "yes" : "no");
}

bool ChatCommand(std::string_view line) {
  for (std::string_view command : {"/votekick", "/kick"}) {
    if (line.size() < command.size() || !Same(line.substr(0, command.size()), command)) continue;
    const std::string_view rest = line.substr(command.size());
    if (!rest.empty() && rest.front() != ' ') continue;
    if (rest.find_first_not_of(' ') == std::string_view::npos) {
      Say("Type /kick and the gamertag of the player to vote out.");
      return true;
    }
    Start(rest);
    return true;
  }
  return false;
}

std::optional<std::string> TakeOutgoing() {
  std::lock_guard lock(g_mutex);
  if (g_auto_pending && Clock::now() >= g_auto_due) {
    g_auto_pending = false;
    if (g_active && !g_mine) {
      g_mine = AutoVote();
      REXLOG_INFO("[vote-kick] voted {} on {} (NHL_VOTE_KICK_AUTO)", g_mine == 1 ? "yes" : "no", g_target);
      Queue(g_mine == 1 ? "yes" : "no");
    }
  }
  if (g_otp && g_side >= 0 && !g_side_sent) {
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
    if (p[0] == "vote" && p.size() >= 7) {
      const bool fresh = !g_active || g_target != p[1];
      g_active = true;
      g_target = p[1];
      g_starter = p[2];
      g_yes = Number(p[3]);
      g_needed = Number(p[4]);
      g_seconds = Number(p[5]);
      // An update the server sent before our ballot reached it must not undo the ballot on screen.
      if (const int mine = Number(p[6]); mine || fresh) g_mine = mine;
      g_vote_at = Clock::now();
      if (fresh) {
        REXLOG_INFO("[vote-kick] {} started a vote to kick {}{}", g_starter, g_target, g_mine == 3 ? " (this player)" : "");
        say = g_mine == 3 ? g_starter + " started a vote to kick you."
                          : g_starter + " started a vote to kick " + g_target + ". F8 yes, F9 no.";
      }
      if (fresh && !g_mine && AutoVote()) {
        g_auto_pending = true;  // sent from TakeOutgoing (the network pump)
        g_auto_due = Clock::now() + std::chrono::seconds(AutoVoteSetting().delay);
      }
    } else if (p[0] == "passed" && p.size() >= 2) {
      g_active = false;
      const bool me = !LocalName().empty() && Same(p[1], LocalName());
      REXLOG_INFO("[vote-kick] {} was voted out{}", p[1], me ? " (this player)" : "");
      Notice(me ? "You were voted out of the match." : p[1] + " was voted out.", me, true);
      say = me ? "You were voted out of the match." : p[1] + " was voted out of the match.";
    } else if (p[0] == "failed" && p.size() >= 2) {
      g_active = false;
      const std::string why = p.size() >= 3 ? p[2] : "";
      REXLOG_INFO("[vote-kick] vote to kick {} failed: {}", p[1], why);
      Notice("Vote to kick " + p[1] + " failed" + (why.empty() ? "." : ": " + why + "."), false, false);
      say = "The vote to kick " + p[1] + " failed" + (why.empty() ? "." : ": " + why + ".");
    } else if (p[0] == "refused" && p.size() >= 2) {
      REXLOG_INFO("[vote-kick] refused: {}", p[1]);
      say = p[1];
    }
  }
  if (!say.empty()) Say(say);
}

}  // namespace nhl::vote_kick
