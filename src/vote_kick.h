// Vote kick, Online Team Play only. Any player can start a vote against another player of the
// game (F1 > Match "Kick", or "/kick <gamertag>" in the chat box); the other players get a popup
// (renderer/core/nhl_chat_overlay.cpp, a side panel every player sees, the target too) and answer with F8 (yes) / F9 (no) or the Match page. The
// Blaze server runs the vote (tools/blazeserver/Components/Blaze/VoteKick.cs): when every player
// but the target says yes, the game's relay drops the target as its lag kick does.
//
// Transport: the chat's Blaze messaging (src/chat_hooks.cpp), type 'vkck', one text line.
// UI only: nothing here touches the match simulation.
//
//   NHL_VOTE_KICK_AUTO=yes|no[:s]  test rigs: answer every vote (after s seconds) (scripts/e2e/three_humans.ps1 -VoteKick)
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace nhl::vote_kick {

constexpr unsigned kType = 0x766B636B;  // 'vkck'

struct State {
  bool available = false;  // in an Online Team Play game
  bool active = false;     // a vote is going on (every player sees it, its target too)
  bool is_target = false;  // this player is the one the vote is about (no ballot)
  std::string target, starter;
  int yes = 0, needed = 0, seconds = 0;
  int mine = 0;  // 0 not voted, 1 yes, 2 no
  // The last outcome, for a few seconds ("X was voted out", "You were voted out of the match").
  std::string notice;
  bool notice_is_me = false;
  bool notice_passed = false;  // passed (someone voted out) or failed
  double notice_age = 1e9;  // seconds since it came
};

// From the network pump: in a game, and whether it is Online Team Play.
void SetGame(bool connected, bool online_team_play);
State Get();
// The player asks: start a vote against `name`, or answer the current one.
void Start(std::string_view name);
void Vote(bool yes);
// "/kick <name>" or "/votekick <name>" typed in chat: true when the line was a vote command.
bool ChatCommand(std::string_view line);

// Transport side (src/chat_hooks.cpp).
std::optional<std::string> TakeOutgoing();
void Received(std::string_view text);

}  // namespace nhl::vote_kick
