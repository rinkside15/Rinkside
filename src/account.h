// The player's RinkSide account, for the F1 menu's Friends and Profile tabs
// (renderer/core/nhl_overlay.cpp). The launcher passes its session as
// NHL_ACCOUNT_TOKEN and the server as NHL_MATCH_SERVER; requests run on a worker
// thread and the menu reads the latest snapshot, so drawing never waits on the
// network. Unavailable (offline play, no account) without both variables.

#pragma once

#include <string>
#include <vector>

namespace nhl::account {

struct Friend {
  std::string username;
  bool online = false;
};

struct Friends {
  bool loaded = false;
  std::vector<Friend> friends;
  std::vector<std::string> incoming, outgoing;  // pending requests
};

struct RecentGame {
  std::string opponent;
  int my_score = -1, their_score = -1;  // -1: not reported
  bool ranked = false, confirmed = false;
  double elo_change = 0, elo_after = 0;
  bool has_elo = false;
};

struct Profile {
  bool loaded = false;
  std::string username, rank;  // rank "Unranked" during placement
  int rating = 1000, placement_played = 0, placement_required = 5;
  int games = 0, wins = 0, losses = 0, draws = 0, goals_for = 0, goals_against = 0;
  std::vector<RecentGame> recent;
};

// Signed in (token and server known).
bool Available();
std::string Username();

// Queue a refresh; the snapshot updates when the reply arrives.
void RefreshProfile();
void RefreshFriends();
// Send or accept a friend request (accept = request someone who asked you).
void AddFriend(const std::string& username);
// Remove a friend, or decline / cancel a request.
void RemoveFriend(const std::string& username);

Profile GetProfile();
Friends GetFriends();
// The last request's problem ("" when fine), e.g. "signed out" after a 401.
std::string LastError();
// Short result of the last friend action, for a status line ("" when none).
std::string LastAction();
bool Busy();

}  // namespace nhl::account
