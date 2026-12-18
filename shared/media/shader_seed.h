// Seed shader/pipeline storage (see shared/media/shader_seed.cpp).

#pragma once

#include <filesystem>

namespace nhl::shader_seed {

// Merges shader_seed.* files from `seed_dir` into the SDK's shader storage
// under `cache_root`. Must run before the SDK opens the storage (OnPostSetup).
void Merge(const std::filesystem::path& seed_dir, const std::filesystem::path& cache_root);

}  // namespace nhl::shader_seed
