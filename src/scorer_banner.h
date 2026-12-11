// EASHL scorer banner: when a human player scores in an EASHL game, a banner slides
// up at the bottom of the screen with their gamertag, Discord picture and career
// EASHL line (goals, assists, points, games), like Rocket League's "SCORED BY".
//
// The goal and its scorer come from the game's goal handler the moment the puck goes in
// (src/scorer_banner.cpp hooks sub_83408820); the career line from the match server's /api/players/<name>/otp
// (src/name_tags.h FetchOtpLine, asked for as soon as a gamertag shows on the ice), which
// counts finished games only, so the goals this game has seen so far are added on top. The overlay is
// renderer/core/nhl_scorer_banner.cpp.
//
//   NHL_SCORER_BANNER=0       off
//   NHL_SCORER_BANNER_TEST=<gamertag>  a banner for that player every 20 s (preview)
//   NHL_SCORER_BANNER_ANYMODE=1         every mode, any scorer (offline tests: NHL players' names)
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace nhl::scorer_banner {

struct Banner {
  uint64_t serial = 0;    // a new banner has a new serial
  uint32_t revision = 0;  // the same banner, updated (its career line came in)
  std::string gamertag;   // the scorer
  int goals = -1, assists = -1, points = -1, games = -1;  // career (-1: unknown)
  int goals_this_game = 0;  // the scorer's goals in this game, this one counted
};

bool Enabled();

// `gamertag` scored in an EASHL game: the banner shows at once, with their line when it
// was fetched already, else the line fills in when it comes.
void OnGoal(const std::string& gamertag);

// A new EASHL game started: per-game goal counts start again.
void OnGameStart();

// Inputs (src/lobby_pictures.cpp, src/name_tag_hooks.cpp): a text field the game lays out
// (only used to notice a new EASHL game), and a gamertag on an on-ice indicator (a scorer's
// name that is one is that player; its career line is fetched ahead of a goal).
void OnTextLaid(const std::string& text, float font);
// `player`: the global player (team * 20 + roster index) the indicator is drawn over, -1 unknown.
void NoteGamertag(const std::string& gamertag, int player = -1);
// Logs the lineup's human players when it changes (checks NoteGamertag's player numbers).
void LogLineup(uint8_t* base);

// The banner to show now, if any (the overlay keeps it up for its own time).
std::optional<Banner> Latest();

}  // namespace nhl::scorer_banner
