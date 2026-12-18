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
// NHL_PROFILE_NAME (shared/profile/profile.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Keep the existing include path for callers that use several online features.
#include "online/client/social/friends_invites.h"
#include "online/client/match/match_rules.h"
#include "online/client/lobby/lobby_sessions.h"
#include "online/client/gm-connected/gmc_ice.h"
#include "shared/frontend/ice_partners.h"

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

// Every loose asset the guest opens (shared/filesystem/loose_tree_device.cpp): the main menu showing
// again puts the player's own roster back after online play.
void OnAssetOpen(std::string_view path);

// GM Connected opened (online/client/gm-connected/gmc32.cpp): its leagues name players by the roster's ids, so the
// online roster goes in at the next front-end update, as before an online game.
void GmcOpened();

// The network pump reports whether a Blaze game is joined (online/client/social/chat_hooks.cpp).
void SetInGame(bool in_game);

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
