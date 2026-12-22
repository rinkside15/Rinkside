// Scorer card backgrounds: the body of the EASHL scorer card (online/client/ui/nhl_scorer_banner.cpp)
// is drawn by one of these, picked by id. Backgrounds are meant to become unlockables: a player's
// chosen background id will come with their profile (like the name-tag colour, online/client/profile/name_tags.h).
// Everyone has "classic"; the others unlock through challenges or at random (kBackgrounds; the match server's
// CARD_BACKGROUNDS has the same ids and challenges and checks them) and are equipped from the F1
// menu's Profile tab (shared/renderer/core/nhl_overlay.cpp).
//
// They are painted pictures the code only moves (nhl_card_art.h; made by tools/content/card_art,
// documentation/tools/card-art.md). Adding one: its picture, a row in kLooks (nhl_card_art.cpp: how it moves) and one in
// kBackgrounds in nhl_scorer_backgrounds.cpp; tools/content/card_previews shows it without the game.
// Keep the left two thirds dark enough for white text (Scrim does it), and keep one under 4000 vertices: a
// draw list holds 65535 (16-bit indices) and the lobby draws one per player. NHL_SCORER_BG_SHEET=1 shows them all.
//
//   NHL_SCORER_BANNER_BG=<id>   every card uses that background (previews and tests);
//                               "cycle": each new card the next background
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

namespace rex::ui {
class ImGuiDrawer;
}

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
  // Where a background's centrepiece goes when the card has room set aside for it (the lobby
  // player card: its picture square, left of the text); empty: the background's own place.
  ImVec2 focus_min{0, 0}, focus_max{0, 0};
  // Only the art, for pictures of it (tools/content/card_previews): the centrepiece in the middle, the
  // scenery the whole way across, nothing darkened for text.
  bool bare = false;
  bool HasFocus() const { return focus_max.x > focus_min.x && focus_max.y > focus_min.y; }
};

using DrawFn = void (*)(const Canvas&);

// What unlocks a background: a career EASHL total (the match server's line for you,
// name_tags::FetchOtpLine), the player level (the same line's), or a grant from the RinkSide team
// (tournaments), or a secret (an easter egg: UnlockSecret; it stays out of every list until
// unlocked), or luck: one of the kRandom ones, picked by the match server, for every five EASHL games,
// redeemed in the launcher. The match server's stat names: goals, assists, points, games, wins, level,
// granted, secret, random.
enum class Stat { kNone, kGoals, kAssists, kPoints, kGames, kWins, kGranted, kLevel, kSecret, kRandom };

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
  // The player level (online/client/ui/nhl_level_badge.h): -1 unknown; XP into it, XP it takes (0 at 100).
  int level = -1, level_xp = 0, level_next = 0;
  std::vector<std::string> granted;
};
// How far along `b`'s challenge you are (0 for granted ones), and whether it is unlocked.
int ProgressOf(const Background& b, const Progress& p);
bool Unlocked(const Background& b, const Progress& p);
// Whether a menu shows `b` at all: a secret one only once unlocked (no padlock, no hint).
bool Listed(const Background& b, const Progress& p);

// Secrets: sends `code` to the match server (POST /api/card-backgrounds/secret, on a thread of its
// own), which unlocks the background it opens for your account. LastSecret() is the latest answer:
// serial counts answers, id is what it unlocked ("" if nothing), error why not ("" when it took).
void UnlockSecret(std::string_view code);
struct Secret {
  uint32_t serial = 0;
  std::string id, error;
};
Secret LastSecret();

// The background you equipped: the match server keeps it (your profile's card_bg, which every
// other game reads) and decides what's unlocked (GET/POST /api/card-backgrounds). The settings
// file's scorer_card_bg is a copy for when the server can't be reached; "classic" by default.
std::string Equipped();
// Equips one on the server (in the background; Equipped() names it at once). EquipError() says
// why the last one didn't take ("" when it did).
void Equip(std::string_view id);
std::string EquipError();

// The picture colour of a player with no profile picture.
inline constexpr uint32_t kNoPicture = 0x2A6FDB;

// The main colour of a picture (RGBA, 8 bits each): the most common vivid hue, averaged, kept
// between dark and light enough to sit under white text; a grey picture gives its average.
uint32_t MainColor(const uint8_t* rgba, size_t pixels);
// MainColor of a player's profile picture (an online player's Discord picture, once downloaded),
// worked out once per picture; kNoPicture without one.
uint32_t PictureColorOf(std::string_view gamertag);

// The default every player has.
inline constexpr std::string_view kDefault = "classic";

// The background with this id; the default for an unknown or empty id.
const Background& Find(std::string_view id);

// Every background, in order (menus, previews).
const Background* All(size_t* count);

// The background id for a player: NHL_SCORER_BANNER_BG when set; your equipped one for you; for
// everyone else the one their match server profile names (the default until it's fetched).
std::string ForGamertag(std::string_view gamertag);

// Pictures built into the game for backgrounds (online/client/ui/nhl_card_pictures.cpp): a texture
// and its size in pixels, made on first use on the UI thread; none until SetDrawer was called or when
// it couldn't be decoded. kPiracyScreen: a frame of the anti-piracy screen clip, 960x540.
enum class Picture { kPiracyScreen };
ImTextureID PictureOf(Picture which, ImVec2* size);
// The overlay's drawer, for pictures' textures (the scorer card overlay sets it at start).
void SetDrawer(rex::ui::ImGuiDrawer* drawer);

// Small helpers for backgrounds.
ImU32 Color(uint32_t rgb, float alpha);
uint32_t Mix(uint32_t rgb, uint32_t to, float t);

}  // namespace nhl::ui::scorer_backgrounds
