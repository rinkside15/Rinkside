// Scorer card backgrounds: the body of the EASHL scorer card (renderer/core/nhl_scorer_banner.cpp)
// is drawn by one of these, picked by id. Backgrounds are meant to become unlockables: a player's
// chosen background id will come with their profile (like the name-tag colour, src/name_tags.h).
// Everyone has "classic"; the others unlock through challenges (kBackgrounds) and are equipped from
// the F1 menu's Profile tab (renderer/core/nhl_overlay.cpp).
//
// Adding one: write a Draw function (paint the whole rectangle; the card draws its picture square,
// text, badge and accent line on top) and add a row to kBackgrounds in nhl_scorer_backgrounds.cpp.
// Keep the left two thirds dark enough for white text.
//
//   NHL_SCORER_BANNER_BG=<id>   every card uses that background (previews and tests);
//                               "cycle": each new card the next background
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

namespace nhl::ui::scorer_backgrounds {

// What a background draws into: the body rectangle and the card's colours.
struct Canvas {
  ImDrawList* draw;
  ImVec2 min, max;    // the body, in pixels
  float scale;        // 1 at 1080p
  float alpha;        // the card's fade, 0..1
  double time;        // seconds since the card appeared (for animated backgrounds)
  uint32_t accent;    // 0xRRGGBB: the scorer's name-tag colour, else RinkSide orange
  ImFont* font;       // for backgrounds with lettering
  uint32_t picture;   // 0xRRGGBB: the main colour of the scorer's profile picture, kNoPicture without one
};

using DrawFn = void (*)(const Canvas&);

// What unlocks a background: a career EASHL total (the match server's line for you,
// name_tags::FetchOtpLine), or a grant from the RinkSide team (tournaments).
enum class Stat { kNone, kGoals, kAssists, kPoints, kGames, kWins, kGranted };

struct Background {
  const char* id;         // stable: saved in profiles and sent by servers, never reused
  const char* name;       // shown in menus
  DrawFn draw;
  const char* challenge;  // how to unlock it, shown while locked ("" for the default)
  Stat stat;
  int need;               // the total `stat` must reach
};

// Your career EASHL line, for the challenges, and the backgrounds the RinkSide team granted you
// (the match server's profile, "scorer_cards"): a granted one is unlocked whatever its challenge.
struct Progress {
  bool known = false;
  int goals = 0, assists = 0, points = 0, games = 0, wins = 0;
  std::vector<std::string> granted;
};
// How far along `b`'s challenge you are (0 for granted ones), and whether it is unlocked.
int ProgressOf(const Background& b, const Progress& p);
bool Unlocked(const Background& b, const Progress& p);

// The background you equipped (saved in the settings file as scorer_card_bg), "classic" by default.
std::string Equipped();
void Equip(std::string_view id);

// The picture colour of a player with no profile picture.
inline constexpr uint32_t kNoPicture = 0x2A6FDB;

// The main colour of a picture (RGBA, 8 bits each): the most common vivid hue, averaged, kept
// between dark and light enough to sit under white text; a grey picture gives its average.
uint32_t MainColor(const uint8_t* rgba, size_t pixels);

// The default every player has.
inline constexpr std::string_view kDefault = "classic";

// The background with this id; the default for an unknown or empty id.
const Background& Find(std::string_view id);

// Every background, in order (menus, previews).
const Background* All(size_t* count);

// The background id for a scorer: NHL_SCORER_BANNER_BG when set; your equipped one for your own
// goals; the default for everyone else until the match server shares players' choices.
std::string ForGamertag(std::string_view gamertag);

// Small helpers for backgrounds.
ImU32 Color(uint32_t rgb, float alpha);
uint32_t Mix(uint32_t rgb, uint32_t to, float t);

}  // namespace nhl::ui::scorer_backgrounds
