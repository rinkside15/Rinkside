// Forfeit votes in team games on a relay (Online Team Play / EASHL lobbies, Drop-In, 3 on 3, club games).
// A player starts one from F1 > Match ("Forfeit"), the pause menu's Forfeit item (online/client/spectating/spectate_ui.cpp
// command "forfeit"), or "/forfeit" in the chat box, once the 1st period is over and their team trails
// by 3 goals or more. Every human on their team gets a side panel (online/client/ui/nhl_chat_overlay.cpp,
// drawn even with chat hidden; nothing goes to chat)
// and answers with F8 (yes) / F9 (no), keyboard keys, or the Match page; the other team sees nothing
// until it passes. The Blaze server runs the vote (online/rust/crates/blazeserver/src/components/
// forfeit_vote.rs): when the whole team says yes, the forfeiting team takes the loss, the other team
// the win, and the relay ends the match for everyone.
//
// Transport: the chat's Blaze messaging (online/client/social/chat_hooks.cpp), type 'frft', one text line.
// UI only: nothing here touches the match simulation.
//
//   NHL_FORFEIT_AUTO=yes|no[:s]  test rigs: answer every vote (after s seconds) (scripts/e2e/three_humans.ps1 -Forfeit)
//   NHL_FORFEIT_TEST=1           test rigs: skip the period and score checks (the claim sent is 0-3 in the 2nd)
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace nhl::forfeit {

constexpr unsigned kType = 0x66726674;  // 'frft'

struct State {
  bool available = false;  // in an online game (F1 shows the row; votes only in team games on the relay)
  bool allowed = false;    // this player may start a vote now (team game, period and score)
  std::string why_not;     // when not allowed, why ("" when not available)
  bool active = false;     // a vote is going on (only the starter's team sees it)
  std::string starter;
  int yes = 0, needed = 0, seconds = 0;
  int mine = 0;  // 0 not voted, 1 yes, 2 no
  // The last outcome or refusal, for a while, in the forfeit panel (never in chat: it may be hidden).
  enum class Notice { kNone, kPassed, kFailed, kRefused };
  std::string notice;
  Notice notice_kind = Notice::kNone;
  bool notice_won = false;  // passed, and this player's team won
  double notice_age = 1e9;     // seconds since it came
};

// From the network pump: in a game, and whether it is a team game on the relay (OSDK_gameMode 3 or 5).
void SetGame(bool connected, bool team_game);
State Get();
// This copy's side (0 home / 1 away) from the match setup (online/client/spectating/observer.cpp), sent to Blaze.
void SetSide(int side);
// The player asks: start a vote for their team, or answer the current one (false when there is none to
// answer, so F8/F9 can go to a vote kick instead).
void Start();
bool Vote(bool yes);
// "/forfeit" typed in chat: true when the line was the command.
bool ChatCommand(std::string_view line);

// Transport side (online/client/social/chat_hooks.cpp).
std::optional<std::string> TakeOutgoing();
void Received(std::string_view text);

}  // namespace nhl::forfeit
