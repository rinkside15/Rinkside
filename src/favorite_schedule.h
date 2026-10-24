#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace nhl::schedule {
// NHL 15's internal franchise slots (Winnipeg retains Atlanta's slot).
inline constexpr std::array<std::string_view, 30> kClubs = {
    "ANA", "WPG", "BOS", "BUF", "CGY", "CAR", "CHI", "COL", "CBJ", "DAL",
    "DET", "EDM", "FLA", "LAK", "MIN", "MTL", "NSH", "NJD", "NYI", "NYR",
    "OTT", "PHI", "UTA", "PIT", "SJS", "STL", "TBL", "TOR", "VAN", "WSH"};
struct Game {
  int favorite = -1, home = -1, away = -1;
  int64_t start = 0;
  std::array<char, 48> date{};
};
void Initialize(const std::filesystem::path &user_root);
// Nonblocking: signals the worker only when the selected club changes.
void Request(int favorite);
std::shared_ptr<const Game> Current(int favorite);
} // namespace nhl::schedule
