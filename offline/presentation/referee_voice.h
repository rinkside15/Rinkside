#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace nhl::referee {
struct Announcement {
  std::string team, duration, foul;
  unsigned number = 0;
  int club = -1;  // the game's team ID. A mod's voice can be for some clubs only.
};
// Look for a mod's voice once at startup, after nhl::mods::Scan.
void LoadVoice(const std::filesystem::path& game);
void Speak(const Announcement& call);
void StopSpeaking();
float JawOpening();
void MixVoice(uint32_t buffer, uint8_t* base);
}  // namespace nhl::referee
