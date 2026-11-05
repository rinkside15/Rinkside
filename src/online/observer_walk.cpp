// Observer menu walk (contract C4): with NHL_OBSERVER=1 the copy reaches the match with no
// user input. It presses buttons through the scripted pad (src/dev_pad.cpp, a command file)
// and finds screens from the assets they open (src/loose_tree_device.cpp). The path follows
// scripts/otp_match.ps1 (P2's walk): language picker, title, first-run prompts and the
// welcome, Community > Lobby, the mode's room, its first game (Blaze lists only the ticket's),
// then A at each setup screen until StartMatch; after the match, A on the post-game menu.
//
// The pad file is NHL_DEV_PAD when set, else one in %TEMP%. NHL_DEV_PAD_REAL defaults to 1, so
// a person can still steer the menus by hand if the walk misses a screen; nothing a pad does
// on this copy reaches the players (the input driver and every send are muted, observer.cpp).
//
// Every anchor below is a HYPOTHESIS (no run has logged these screens' opens yet): each wait
// times out and the walk goes on blind, with the rig's timings.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <rex/logging.h>

#include "src/online/observer.h"

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum class Mode { kTeamPlay, kVersus, kHut };

// The assets that mark a screen (leaf names, lower case).
constexpr const char* kAnchors[] = {
    "languageselect.big",         // boot language picker
    "03_pressstart.big",          // title
    "pressstart.big",             // title overlay
    "nhlmainmenubackground.big",  // main menu
    "nhl_proshopnotification.big",  // the welcome notification (src/branding_assets.cpp)
    "roomlistscreen.big",         // Community > Lobby: the room list
    "otproom.big",                // Team Play Lobby room
    "room.big",                   // Versus Lobby room
    "nhlsideselectscreen.big",    // Team Play: side select
    "nhlteamselectscreen.big",    // Versus: select teams
    "01_selectteams08.big",       // HUT: select teams
    "nhlposlockscreen.big",       // Team Play: position lock
    "onlinepostgame.big",         // post-game menu
};

const bool g_walk = [] {
  const char* v = std::getenv("NHL_OBSERVER");
  return v && std::strcmp(v, "1") == 0;
}();

std::mutex g_mutex;
std::condition_variable g_cv;
std::map<std::string, Clock::time_point> g_opened;  // anchor -> last open
Clock::time_point g_started{};                       // last StartMatch (epoch: none)

std::string g_pad;
const Clock::time_point g_boot = Clock::now();  // process start, near enough

Mode ReadMode() {
  const char* v = std::getenv("NHL_OBSERVER_MODE");
  const std::string m = v ? v : "teamplay";
  if (m == "versus") return Mode::kVersus;
  if (m == "hut") return Mode::kHut;
  if (m != "teamplay") REXLOG_WARN("[observer] walk: unknown NHL_OBSERVER_MODE '{}', using teamplay", m);
  return Mode::kTeamPlay;
}

bool Seen(std::initializer_list<const char*> names, Clock::time_point since) {
  for (const char* n : names)
    if (auto it = g_opened.find(n); it != g_opened.end() && it->second >= since) return true;
  return false;
}

// Waits until one of `names` opens at or after `since`; false on timeout.
bool WaitFor(std::initializer_list<const char*> names, Clock::time_point since, std::chrono::seconds limit) {
  std::unique_lock lock(g_mutex);
  const bool seen = g_cv.wait_for(lock, limit, [&] { return Seen(names, since); });
  if (!seen) REXLOG_WARN("[observer] walk: {} not seen in {} s, going on", *names.begin(), limit.count());
  return seen;
}

bool Started(Clock::time_point since = {}) {
  std::lock_guard lock(g_mutex);
  return g_started != Clock::time_point{} && g_started >= since;
}

// Appends pad commands once the dev pad has taken the previous ones (it empties the file when
// it reads it), so a write never lands between its read and its truncate.
void Send(std::initializer_list<const char*> lines) {
  for (int i = 0; i < 200; ++i) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(g_pad, ec);
    if (ec || size == 0) break;
    std::this_thread::sleep_for(50ms);
  }
  std::ofstream out(g_pad, std::ios::app);
  std::string joined;
  for (const char* l : lines) {
    out << l << '\n';
    joined += std::string(joined.empty() ? "" : ", ") + l;
  }
  REXLOG_INFO("[observer] walk: {}", joined);
}

void Walk() {
  std::this_thread::sleep_for(5s);  // started at static init: let logging start
  if (!nhl::observer::On()) return;
  const Mode mode = ReadMode();
  const Clock::time_point boot = g_boot;
  REXLOG_INFO("[observer] walk: mode {}, pad file {}", int(mode), g_pad);

  if (WaitFor({"languageselect.big"}, boot, 90s)) {
    std::this_thread::sleep_for(2s);
    Send({"A"});
  }
  // Title: START is ignored until the game is ready.
  WaitFor({"03_pressstart.big", "pressstart.big"}, boot, 90s);
  for (int i = 0; i < 20; ++i) {
    {
      std::lock_guard lock(g_mutex);
      if (Seen({"nhlmainmenubackground.big", "nhl_proshopnotification.big"}, boot)) break;
    }
    Send({"START"});
    std::this_thread::sleep_for(6s);
  }
  // A fresh profile's first-run prompts (gamer type, style, controls, favorite team,
  // tutorial) take one A each; then "connecting", then the welcome.
  if (!WaitFor({"nhl_proshopnotification.big"}, boot, 25s)) {
    for (int i = 0; i < 8 && !WaitFor({"nhl_proshopnotification.big"}, boot, 8s); ++i) Send({"A"});
  }
  std::this_thread::sleep_for(4s);
  Send({"A"});  // Continue
  std::this_thread::sleep_for(6s);
  const Clock::time_point menu = Clock::now();
  Send({"DOWN", "wait 1500", "A", "wait 4000", "DOWN", "wait 1500", "A"});  // Community > Lobby
  WaitFor({"roomlistscreen.big"}, menu, 40s);
  std::this_thread::sleep_for(4s);
  const Clock::time_point rooms = Clock::now();
  if (mode == Mode::kTeamPlay)
    Send({"DOWN", "wait 1500", "A"});  // Team Play Lobby
  else
    Send({"A"});  // Versus Lobby (the first room); HUT games are 1v1 too (HYPOTHESIS: listed there)
  WaitFor({"otproom.big", "room.big"}, rooms, 30s);
  std::this_thread::sleep_for(5s);
  const Clock::time_point join = Clock::now();
  Send({"A", "wait 3000", "A", "wait 3000", "A"});  // the game > Join Game Session > OK

  // Setup: A at the first screen (Set Ready / Select Teams), A 15 s later (Advance / Select
  // Jerseys), then A at position lock, again every 30 s until the match loads. A mid-match
  // joiner may pass these screens quickly or not at all.
  if (WaitFor({"nhlsideselectscreen.big", "nhlteamselectscreen.big", "01_selectteams08.big"}, join, 90s) &&
      !Started(join)) {
    std::this_thread::sleep_for(3s);
    Send({"A"});
  }
  std::this_thread::sleep_for(15s);
  if (!Started(join)) Send({"A"});
  const Clock::time_point lock_screen = Clock::now();
  for (int i = 0; i < 3 && !Started(join); ++i) {
    if (i == 0) WaitFor({"nhlposlockscreen.big"}, lock_screen, 25s);
    if (Started(join)) break;
    Send({"A"});
    std::unique_lock lock(g_mutex);
    g_cv.wait_for(lock, 30s, [&] { return g_started != Clock::time_point{} && g_started >= join; });
  }
  {
    std::unique_lock lock(g_mutex);
    g_cv.wait(lock, [&] { return g_started != Clock::time_point{} && g_started >= join; });
  }
  REXLOG_INFO("[observer] walk: the match is loading");

  // Post-game (HYPOTHESIS: the menu's first entry leaves to the lobby, the stock way out).
  const Clock::time_point match = Clock::now();
  {
    std::unique_lock lock(g_mutex);
    g_cv.wait(lock, [&] { return Seen({"onlinepostgame.big"}, match); });
  }
  std::this_thread::sleep_for(10s);
  Send({"A"});
  REXLOG_INFO("[observer] walk: done");
}

// The pad file, set before the dev pad first reads NHL_DEV_PAD (at the first pad poll).
const bool g_setup = [] {
  if (!g_walk) return false;
  if (const char* pad = std::getenv("NHL_DEV_PAD"); pad && *pad) {
    g_pad = pad;
  } else {
    const char* tmp = std::getenv("TEMP");
    g_pad = (std::filesystem::path(tmp ? tmp : ".") /
             ("rinkside-observer-pad-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) +
              ".txt"))
                .string();
    _putenv_s("NHL_DEV_PAD", g_pad.c_str());
  }
  if (!std::getenv("NHL_DEV_PAD_REAL")) _putenv_s("NHL_DEV_PAD_REAL", "1");
  std::thread(Walk).detach();
  return true;
}();

}  // namespace

namespace nhl::observer {

void OnAssetOpen(std::string_view path) {
  if (!g_walk) return;
  const size_t slash = path.find_last_of("\\/");
  std::string leaf(path.substr(slash == std::string_view::npos ? 0 : slash + 1));
  std::transform(leaf.begin(), leaf.end(), leaf.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  if (std::none_of(std::begin(kAnchors), std::end(kAnchors), [&](const char* a) { return leaf == a; })) return;
  REXLOG_INFO("[observer] walk: {} opened", leaf);
  {
    std::lock_guard lock(g_mutex);
    g_opened[leaf] = Clock::now();
  }
  g_cv.notify_all();
}

void OnStartMatch() {
  {
    std::lock_guard lock(g_mutex);
    g_started = Clock::now();
  }
  g_cv.notify_all();
}

}  // namespace nhl::observer
