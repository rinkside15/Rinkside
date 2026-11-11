#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>
namespace nhl::branding {
// Starts fetching the player's latest ranked game for the menu notification, so
// PrepareAssets need not wait for the match server. Call once, early.
void StartWelcomeFetch();
void PrepareAssets(const std::filesystem::path &compiled_root,
                   const std::filesystem::path &writable_cache);
// An arena .rx2 (rendering/ stadium, jumbotron, icesurface, puck, banner) with the EA logos in
// it redrawn as RinkSide art, base level and mips; nullptr when the file holds
// none of them (or cannot be patched, which is logged). *redrawn counts the
// replaced logos.
std::shared_ptr<const std::vector<uint8_t>> PatchArenaTextures(const std::vector<uint8_t> &rx2,
                                                               unsigned *redrawn = nullptr);
}
