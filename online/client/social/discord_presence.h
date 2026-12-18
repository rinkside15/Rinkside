// Discord Rich Presence: what the player is doing, on their Discord profile.
//
// Talks to the Discord desktop app over its local IPC pipe (\\.\pipe\discord-ipc-N,
// the protocol the Discord RPC libraries use), so no SDK ships with the game. The
// application id comes from NHL_DISCORD_APP_ID, else from the match server
// (GET /api/discord/app, the same Discord application as the sign-in); without one,
// or with the setting off (nhl_settings.h discord_presence), nothing runs.
//
// What it shows:
//   in the menus:  "In the menus" (and the mode's menus once one is entered)
//   in a match:    the mode ("Play Now", "EASHL Drop-In", "Online Versus", ...) and
//                  the score with the period and clock ("TOR 2 - 1 MTL · 2nd 12:34")
//   always:        the RinkSide logo; signed in, the rank badge with name and rating.
//
// The mode: online, the joined Blaze game's attributes (online/client/match/match_rules.cpp);
// offline, the last mode-entry menu the game opened (game/screens/<mode>/modeentry.big).
// The score: the scoreboard on screen (online/client/match/live_score.h).
//
// NHL_DISCORD_LOG=1 logs each activity sent.

#pragma once

#include <string>
#include <string_view>

namespace nhl::discord_presence {

// The setting is on (the presence thread runs once it has an application id).
bool Enabled();

// Starts Discord presence when enabled, plus launcher activity for signed-in accounts
// independently of the Discord setting. Call once at startup.
void Start();

// A loose asset opened (shared/filesystem/loose_tree_device.cpp): tracks the mode menus.
void OnAssetOpen(std::string_view path);

// Testable pieces (pure, no Discord needed).
struct Activity {
  std::string details, state;     // the two lines under the game name
  std::string large_text, small_image, small_text;
  long long start_unix = 0;       // "elapsed" timer origin; 0 none
  bool operator==(const Activity&) const = default;
};
// The offline mode a mode-entry menu path is for ("" when it isn't one).
std::string ModeForAssetPath(std::string_view path);
// The online mode name for an OSDK_gameMode value and the EASHL flags ("" for -1).
std::string OnlineModeName(int osdk_game_mode, bool eashl, bool lobby_session, bool three_on_three);
// The SET_ACTIVITY frame's JSON for an activity (pid = this process).
std::string ActivityJson(const Activity& a, const std::string& large_image_url, unsigned long pid,
                         int nonce);

}  // namespace nhl::discord_presence
