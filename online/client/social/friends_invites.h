#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nhl::online {

// A game invite from a friend waiting for an answer (the F1 Friends tab asks): who sent it,
// and what to, when the server knows the sender's mode ("a Versus game"; else ""). `league`:
// a GM Connected league invite (what = "their GM Connected league <name>"), which is only
// shown: the league is joined from GM Connected > Search Leagues.
bool PendingInvite(std::string* from, std::string* what = nullptr, bool* league = nullptr);
// Accepting tells the game, which then joins the inviter (XN_LIVE_INVITE_ACCEPTED); a
// league invite is only taken off the screen.
void AnswerInvite(bool accept);
// The same accepted-invite flow, for Blaze game `game_id` with no inviter: the game's own
// invite handling sends the JoinGame (online/client/spectating/observer_session.cpp, RequestSpectate).
void AcceptGameInvite(uint32_t game_id);

// The Guide's friends list, which Online Team Play's "Invite Friends" opens
// (XamShowFriendsUI): the overlay shows it while open and sends the invites.
struct InviteFriend {
  uint64_t xuid = 0;
  std::string name;
  bool online = false;
  // 0 not invited, 1 sending, 2 delivered, 3 not in the game, 4 no answer
  int invite = 0;
};
bool InvitePickerOpen();
// The game was handed a right-stick press (shared/input/input_block.cpp): only a friends
// list the game asks for right after opens.
void NoteInviteButton();
// The left stick in the online menus (not in gameplay) opens the invite list itself
// instead of the game's own friends screen, whose rows draw empty
// (shared/input/input_block.cpp keeps the press from the game).
bool LeftStickInvites();
void OpenInvites();
// Whether there is a game session to invite friends to (the list says to create one first).
bool HasInviteSession();
// False while the server is still sending the list.
bool InvitePickerFriends(std::vector<InviteFriend>* out);
void InviteToGame(uint64_t xuid);
void CloseInvitePicker();

// Whether this console is in a game against a friend: the game it joined from an
// accepted invite, or the one it invited a friend to (an invite marks the game
// it's in, or else the next one joined within a few minutes), until that game is
// left. The overlay only offers the engine tunables there.
bool InFriendGame();

}  // namespace nhl::online
