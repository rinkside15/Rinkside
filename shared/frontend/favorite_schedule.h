#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace nhl::schedule {
// First 30 entries are legacy franchise slots; Winnipeg retains Atlanta's slot.
// Last two are host schedule indices, translated to virtual frontend IDs.
inline constexpr std::array<std::string_view, 32> kClubs = {
    "ANA", "WPG", "BOS", "BUF", "CGY", "CAR", "CHI", "COL", "CBJ", "DAL", "DET",
    "EDM", "FLA", "LAK", "MIN", "MTL", "NSH", "NJD", "NYI", "NYR", "OTT", "PHI",
    "UTA", "PIT", "SJS", "STL", "TBL", "TOR", "VAN", "WSH", "SEA", "VGK"};
struct Game {
  int favorite = -1, home = -1, away = -1;
  int64_t start = 0;
  std::array<char, 48> date{};
};
void Initialize(const std::filesystem::path &user_root);
// Nonblocking: signals the worker only when the selected club changes.
void Request(int favorite);
std::shared_ptr<const Game> Current(int favorite);
// The current profile choice, even when the schedule is unavailable.
int SelectedClub();
// The same matchup requested by the main menu, if still upcoming.
std::shared_ptr<const Game> Selected();
// Extra favourites live in host user-data, never in the native roster ID byte.
// Returns schedule index 30/31, or -1 for the game's normal profile choice.
int ExtraFavorite();
void SetExtraFavorite(int schedule_index);
} // namespace nhl::schedule
