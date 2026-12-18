#pragma once
#include <filesystem>
#include <string_view>

namespace nhl::modern {
// These belong only to the frontend. They must never reach roster/gameplay
// APIs.
inline constexpr int kSeattle = 0x70000001;
inline constexpr int kVegas = 0x70000002;
struct Team {
  int id, art;
  std::string_view abbreviation, full_name, short_name, color, secondary;
};
inline constexpr Team kTeams[] = {
    {kSeattle, 90001, "SEA", "Seattle Kraken", "Seattle", "0x99D9D9",
     "0x001628"},
    {kVegas, 90002, "VGK", "Vegas Golden Knights", "Vegas", "0xB4975A",
     "0x333F42"},
    {22, 90003, "UTA", "Utah Mammoth", "Utah", "0x6CACE4", "0x010101"}};
inline const Team *Find(int id) {
  for (const auto &team : kTeams)
    if (team.id == id)
      return &team;
  return nullptr;
}
// Generates game-compatible wrappers using the player's own t0.big template.
// Writes new files under `writable_cache` (the app passes <game>/_mods), never into
// _compiled, and only when their contents changed.
void PrepareAssets(const std::filesystem::path &compiled_root,
                   const std::filesystem::path &writable_cache);
bool ArtReady(int id);
} // namespace nhl::modern
