#pragma once
#include <filesystem>
namespace nhl::branding {
void PrepareAssets(const std::filesystem::path &compiled_root,
                   const std::filesystem::path &writable_cache);
}
