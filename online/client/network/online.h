// Native online play: the game's own EA Blaze + DirtySock online mode, run
// against a private Blaze server (online/blazeserver), with Xbox Live emulated
// just far enough for the title's netcode to run peer to peer.
//
//   NHL_ONLINE=1                  enable (everything below is inert otherwise)
//   NHL_ONLINE_SERVER=<host>      Blaze server (IPv4 or name); every *.ea.com lookup resolves
//                                 here (default 127.0.0.1)
//   NHL_ONLINE_IP=<ipv4>          this console's address as peers see it. Sockets
//                                 bound to INADDR_ANY bind to it instead, so two
//                                 copies on one PC can use 127.0.0.2 / 127.0.0.3
//                                 with the game's fixed ports. Unset: the primary
//                                 LAN address, sockets bind as the game asks.
//   NHL_ONLINE_TRACE=1            log network / Live diagnostics (default off; 2 includes packet calls)
//
// Player 1 is signed in to "Live" with an online XUID derived from
// NHL_PROFILE_NAME (online/client/profile/profile.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nhl::branding {
enum class IcePartner;  // shared/frontend/branding.h
}

struct PPCContext;

namespace nhl::online {

bool Enabled();
bool Trace();
// Network byte order, as stored in guest in_addr fields.
uint32_t ServerAddr();
// The address this console advertises: the game tunnel's virtual address once a WELCOME gave
// one (it can change), else NHL_ONLINE_IP or the LAN address.
uint32_t LocalAddr();
// True when NHL_ONLINE_IP was given (bind INADDR_ANY to LocalAddr()).
bool PinnedLocalAddr();
// True once the online sign-in has begun (its country step ran): the first-run prompts are done.
bool SignInStarted();

// Online-form XUID (0x0009...) for an offline profile XUID.
uint64_t OnlineXuid(uint64_t offline_xuid);

// The name the player's XUID is built from: the one the account signed up with
// (NHL_PROFILE_ID, from the launcher), which stays the same when the username
// changes, so saves, clubs and the tunnel address stay the player's. Else the
// profile name (NHL_PROFILE_NAME), else "Player".
std::string ProfileIdName();

// Every loose asset the guest opens (offline/mods/loose_tree_device.cpp): the main menu showing
// again puts the player's own roster back after online play.
void OnAssetOpen(std::string_view path);

// GM Connected opened (online/client/gm-connected/gmc32.cpp): its leagues name players by the roster's ids, so the
// online roster goes in at the next front-end update, as before an online game.
void GmcOpened();

}  // namespace nhl::online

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
// The network pump reports whether a Blaze game is joined (online/client/social/chat_hooks.cpp).
void SetInGame(bool in_game);

// EASHL rules (online/client/match/match_rules.cpp): the network pump hands over the joined
// Blaze game (0 for none); in an EASHL game a major brings no game misconduct.
void UpdateMatchRules(PPCContext &ctx, uint8_t *base, uint32_t game);
bool EashlRules();
// EASHL fights (online/client/match/fight_rules.cpp): a club game or a Team Play game with OTP Club
// Rules on, where only both players' Y starts a fight.
bool EashlFights();
// Online Team Play or EASHL (the dedicated relay's games, 3+ players).
bool TeamPlayGame();
// An Online Team Play game (OSDK_gameMode 3: matchmade or a lobby session, not an EASHL club game):
// where vote kick is (online/client/match/vote_kick.h).
bool OnlineTeamPlay();
// EASHL 3 on 3 (online/client/lobby/three_on_three.cpp): a lobby session made with Skaters 3 (NHL_3V3=1 forces it).
bool ThreeOnThree();
void EnableFormatBoard();
void SetFormatBoard(int players);
bool FormatHost();
int FormatPlayers();
bool RequestFormat(int skaters);
std::string FormatMessage(uint64_t game_id);
// A 3 on 3 game's outdoor rink lays its ice decals onto the frosty ice (NHL_3V3_OUTDOOR_ICE=0: off,
// for a before/after look).
bool ThreeOnThreeOutdoorIce();
// GM Connected's ice (online/client/gm-connected/gmc_ice.cpp): its logo in the playoffs logo's slots while GM Connected is
// open (from its series until the main menu shows, GmcIceOpen); GmcIceLogoId() the ad id that carries it.
// IceAd(slot, id): the id ad slot `slot` takes, -1 its own.
bool GmcIce();
void GmcIceOpen(bool open);
uint16_t GmcIceLogoId();
int IceAd(uint32_t slot, uint16_t id);
// The centre-zone partner logos on every ice (online/client/match/ice_partners.cpp). IcePartnerAd(slot, id): the id ad
// slot `slot` takes for them, -1 its own; IsIcePartnerAd(id): id carries one; IcePartnerFile(name): the logo
// an icesurface file is served with.
int IcePartnerAd(uint32_t slot, uint16_t id);
bool IsIcePartnerAd(int id);
nhl::branding::IcePartner IcePartnerFile(std::string_view name);
void SetThreeOnThreeSession(bool on);
// Lobby sessions' positions (online/client/lobby/lobby_positions.cpp): the lineups in the log, and the
// front end's trace lines, which carry each player's pick as the game starts.
void LogLineup(uint8_t *base, const char *why);
void LogLineupChange(uint8_t *base, const char *why);
void OnAptTrace(std::string_view text);
inline constexpr int kRoomColumns = 3;
struct RoomSession {
  uint64_t id;
  int players, capacity;
  bool three;
};
struct RoomGrid {
  std::vector<RoomSession> games;
  int selected = 0;
  bool loaded = false, open = false;
};
enum class RoomForm { None, Create, Password };
struct LobbyRow { std::string name; int index; bool locked; };
RoomForm CurrentRoomForm();
void SubmitRoomForm(bool cancel, std::string name, std::string password);
LobbyRow LobbyInfo(const std::string& name);
// select: the main menu's Y handler only selects the item (RSgrid:?select), without opening it.
void PointAt(std::string_view query, int index, bool select = false);
// Play Now Select Teams: controller id's side, 0 home, 1 away, 2 neutral (from the screen's trace).
int ControllerSide(int id);
bool PickSession(uint64_t id);
bool TakeRoomText(std::string& text);
RoomGrid RoomSessions();
void ShowRoomGrid(bool active, bool full);
int TakeRoomReply();
// The joined Blaze game's OSDK_gameMode (1 Versus, 3 Team Play, 5 EASHL Club, 6 HUT; -1 none;
// online/client/match/match_rules.cpp), for Discord Rich Presence (online/client/social/discord_presence.h).
int OnlineGameMode();
// Co-op Play a Friend: an Online Versus game reached through a friend invite, where both friends may take
// one side against the CPU (online/client/lobby/coop_versus_assets.inc; the front end asks through
// ION_GameSetup.IsSelectPlayNowOnBoot, online/client/lobby/three_on_three.cpp). NHL_COOP_VERSUS=0: off.
bool CoopVersus();
// In an online game or its lobby (SetInGame).
bool InOnlineGame();
// A lobby Team Play session (its ClubRules attribute "0" or "1"; online/client/match/match_rules.cpp).
bool LobbySession();
// Its Club Rules: 1 on, 0 off, -1 not a lobby session.
int LobbySessionClubRules();

// Create Game Session's Ejections setting (online/client/lobby/session_settings.cpp), around each
// online setting's registration (sub_831ECC80's hook in online.cpp).
void BeforeSettingRegistered(PPCContext &ctx, uint8_t *base);

// Round trip to the RinkSide server in milliseconds, measured every couple of
// seconds on the game tunnel. -1: not online through the tunnel; -2: the server
// hasn't answered for a few seconds.
int ServerPingMs();

// The F1 counter's ping: in a peer-to-peer match the round trip to the other player (the
// path game traffic takes: direct, or through the tunnel), else ServerPingMs().
int CounterPingMs();

// Voice chat (online/client/social/voice.h) over the game tunnel: whether there is one (it starts the
// receiver, which hands kinds 11 and 13 to nhl::voice::OnTunnelPacket), and a send.
bool VoiceTunnel();
void VoiceSend(uint8_t kind, const void* body, size_t len);

}  // namespace nhl::online
