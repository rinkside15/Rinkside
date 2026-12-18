// Seed shader/pipeline storage, so a first launch doesn't hitch on pipelines.
//
// The SDK stores every guest shader (<title>.xsh) and pipeline description
// (<title>.fsi.vk.xpso) it meets in <cache_root>/shaders/shareable, and on the
// next launch creates all stored pipelines during boot. Until a pipeline is
// stored, the first draw that needs it compiles it mid-game: the frame is not
// presented while a placeholder stands in, a 0.2-0.8 s freeze on the fsi path.
//
// A file "shader_seed.<name>" beside the exe is merged into storage file
// <name>: copied when the storage file is missing or has a different header
// (format version), otherwise its records are appended once, unless the storage
// already holds them in one piece - the SDK skips duplicate shaders and
// pipelines on load, but the bytes would stay. A marker file
// (<name>.seeded-<seed size>, older markers removed) records a successful merge
// so it isn't repeated. Limit: a re-recorded seed that shares only some
// records with the stored one is still appended whole (one copy per release);
// a per-record merge needs the SDK's record formats.
//
// The descriptions are guest Xenos state (driver-independent), so a seed
// recorded on one PC works on any; the .xsh holds the game's shader microcode.

#include "shared/media/shader_seed.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include <rex/logging.h>

namespace nhl::shader_seed {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kPrefix = "shader_seed.";

// Header sizes: .xsh {magic, version}; .xpso {magic, magic_api, version}.
size_t HeaderSize(const fs::path& name) {
  return name.extension() == ".xsh" ? 8 : 12;
}

std::vector<char> ReadAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::vector<char>(std::istreambuf_iterator<char>(f), {});
}

void MergeOne(const fs::path& seed, const fs::path& target) {
  std::error_code ec;
  const uintmax_t seed_size = fs::file_size(seed, ec);
  if (ec) return;
  const fs::path marker =
      target.parent_path() / (target.filename().string() + ".seeded-" + std::to_string(seed_size));
  if (fs::exists(marker, ec)) return;

  const std::vector<char> seed_bytes = ReadAll(seed);
  const size_t header = HeaderSize(target);
  if (seed_bytes.size() <= header) return;

  std::vector<char> target_bytes = ReadAll(target);
  const bool same_header =
      target_bytes.size() >= header &&
      std::equal(seed_bytes.begin(), seed_bytes.begin() + header, target_bytes.begin());
  bool written = true;
  if (same_header) {
    // Storage that already holds this seed's records in one piece (a merge whose marker was lost,
    // or a seed re-shipped at a new size that starts with them) gains nothing from a second copy.
    const auto body = seed_bytes.begin() + std::ptrdiff_t(header);
    if (std::search(target_bytes.begin() + std::ptrdiff_t(header), target_bytes.end(),
                    std::boyer_moore_horspool_searcher(body, seed_bytes.end())) == target_bytes.end()) {
      written = bool(std::ofstream(target, std::ios::binary | std::ios::app)
                         .write(seed_bytes.data() + header, std::streamsize(seed_bytes.size() - header)));
      REXLOG_INFO("[shader-seed] merged {} bytes into {}", seed_bytes.size() - header,
                  target.string());
    } else {
      REXLOG_INFO("[shader-seed] {} already holds the seed", target.string());
    }
  } else {
    written = bool(std::ofstream(target, std::ios::binary | std::ios::trunc)
                       .write(seed_bytes.data(), std::streamsize(seed_bytes.size())));
    REXLOG_INFO("[shader-seed] {} {} from the seed",
                target_bytes.empty() ? "created" : "replaced (format changed)", target.string());
  }
  if (!written) {
    REXLOG_WARN("[shader-seed] could not write {}; the merge runs again at the next launch", target.string());
    return;
  }
  // One marker per storage file: an older seed's marker would never match again.
  const std::string prefix = target.filename().string() + ".seeded-";
  for (const auto& de : fs::directory_iterator(target.parent_path(), ec))
    if (de.path().filename().string().rfind(prefix, 0) == 0) fs::remove(de.path(), ec);
  std::ofstream(marker, std::ios::trunc);
}

}  // namespace

void Merge(const fs::path& seed_dir, const fs::path& cache_root) {
  std::error_code ec;
  const fs::path storage = cache_root / "shaders" / "shareable";
  for (const auto& de : fs::directory_iterator(seed_dir, ec)) {
    const std::string name = de.path().filename().string();
    if (!de.is_regular_file() || name.rfind(kPrefix, 0) != 0) continue;
    fs::create_directories(storage, ec);
    MergeOne(de.path(), storage / name.substr(kPrefix.size()));
  }
}

}  // namespace nhl::shader_seed
