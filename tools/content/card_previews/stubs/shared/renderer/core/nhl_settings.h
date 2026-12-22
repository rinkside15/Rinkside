// Stand-in for the game's settings file (card_previews builds the backgrounds without the game).
#pragma once
#include <string>
namespace nhl {
inline std::string LoadString(const std::string&, const std::string& fallback) { return fallback; }
inline void SaveSetting(const std::string&, const std::string&) {}
}  // namespace nhl
