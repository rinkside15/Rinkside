// EASHL scorer banner: when a human player scores in an EASHL game, a banner slides
// up at the bottom of the screen with their gamertag, Discord picture and career
// EASHL line (goals, assists, points, games), like Rocket League's "SCORED BY".
//
// The goal and its scorer come from the game's own goal overlay (OnTextLaid, below);
// the career line from the match server's /api/players/<name>/otp
// (src/name_tags.h FetchOtpLine), which counts finished games only, so the goals
// this game has seen so far are added on top. The overlay is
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
  std::string gamertag;   // the scorer
  int goals = -1, assists = -1, points = -1, games = -1;  // career (-1: unknown)
  int goals_this_game = 0;  // the scorer's goals in this game, this one counted
};

bool Enabled();

// The game saw `gamertag` score in an EASHL game. Fetches their line (async) and
// shows the banner once it is in, or after a short wait without it.
void OnGoal(const std::string& gamertag);

// A new EASHL game started: per-game goal counts start again.
void OnGameStart();

// The detector's inputs (src/lobby_pictures.cpp, src/name_tag_hooks.cpp): a text field the
// game lays out (its text and font size), and a gamertag on an on-ice indicator. The game's
// goal overlay lays out the scorer's name in big type ("NAME (2)") and then its description
// ("1:42   Even Strength Goal"); a name that is a gamertag on the ice is the scorer.
void OnTextLaid(const std::string& text, float font);
void NoteGamertag(const std::string& gamertag);

// The banner to show now, if any (the overlay keeps it up for its own time).
std::optional<Banner> Latest();

}  // namespace nhl::scorer_banner
