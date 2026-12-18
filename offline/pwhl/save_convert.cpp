// PWHL expansion: older saves converted on disk at boot (offline/pwhl/save_convert.h).

#include "offline/pwhl/save_convert.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <rex/logging.h>

#include "offline/pwhl/rinksave/save_zlib.h"
#include "offline/pwhl/rinksave/upgrade.h"
#include "offline/rosters/roster_upgrade.h"

namespace rinkside {
namespace {
thread_local const nhl::pwhl::Inflate* t_inflate = nullptr;
thread_local const nhl::pwhl::Deflate* t_deflate = nullptr;
}  // namespace

uLong Crc32(uLong crc, const unsigned char* data, uInt size) {
  static const auto table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  uint32_t c = ~uint32_t(crc);
  for (uInt i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  return ~c;
}

int Uncompress(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong* source_len) {
  if (!t_inflate) return Z_DATA_ERROR;
  const std::vector<uint8_t> out = (*t_inflate)(std::vector<uint8_t>(source, source + *source_len), uint32_t(*dest_len));
  if (out.empty() || out.size() > *dest_len) return Z_DATA_ERROR;
  std::memcpy(dest, out.data(), out.size());
  *dest_len = uLongf(out.size());
  return Z_OK;
}

int Compress(unsigned char* dest, uLongf* dest_len, const unsigned char* source, uLong source_len, int) {
  if (!t_deflate) return Z_DATA_ERROR;
  const std::vector<uint8_t> out = (*t_deflate)(source, uint32_t(source_len), uint32_t(*dest_len));
  if (out.empty() || out.size() > *dest_len) return Z_DATA_ERROR;
  std::memcpy(dest, out.data(), out.size());
  *dest_len = uLongf(out.size());
  return Z_OK;
}
}  // namespace rinkside

namespace nhl::pwhl {
namespace {

std::string Utf8(const std::filesystem::path& p) {
  const std::u8string s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

// Every profile's save files (<user data>/<xuid>/454109EC/00000001/<NAME>/<NAME>) of the four kinds.
std::vector<std::filesystem::path> Saves() {
  std::vector<std::filesystem::path> out;
  std::error_code ec;
  const auto& root = nhl::roster_upgrade::UserRoot();
  if (root.empty() || !std::filesystem::is_directory(root, ec)) return out;
  for (const auto& profile : std::filesystem::directory_iterator(root, ec)) {
    const auto saves = profile.path() / "454109EC" / "00000001";
    if (profile.path().filename().wstring().size() != 16 || !std::filesystem::is_directory(saves, ec)) continue;
    for (const auto& folder : std::filesystem::directory_iterator(saves, ec)) {
      const std::wstring name = folder.path().filename().wstring();
      const auto file = folder.path() / name;
      for (const wchar_t* kind : {L"ROSTER ", L"SEASON ", L"DYNASTY ", L"BEAPRO "}) {
        if (name.rfind(kind, 0) == 0 && std::filesystem::is_regular_file(file, ec)) out.push_back(file);
      }
    }
  }
  return out;
}

// The original kept under <user data>/save-backups/<profile>/ (a different file of the same name: name.2, .3, ...).
bool Backup(const std::filesystem::path& path, uintmax_t size, std::filesystem::path* where) {
  std::error_code ec;
  const auto profile = path.parent_path().parent_path().parent_path().parent_path().filename();
  const auto dir = nhl::roster_upgrade::UserRoot() / "save-backups" / profile;
  std::filesystem::create_directories(dir, ec);
  const auto leaf = path.filename();
  auto backup = dir / leaf;
  for (int n = 2; std::filesystem::exists(backup, ec) && std::filesystem::file_size(backup, ec) != size; ++n)
    backup = dir / std::filesystem::path(leaf).concat("." + std::to_string(n));
  if (!std::filesystem::exists(backup, ec)) std::filesystem::copy_file(path, backup, ec);
  *where = backup;
  return !ec;
}

}  // namespace

int ConvertSaves(const Inflate& inflate, const Deflate& deflate) {
  rinkside::t_inflate = &inflate;
  rinkside::t_deflate = &deflate;
  struct Reset {
    ~Reset() {
      rinkside::t_inflate = nullptr;
      rinkside::t_deflate = nullptr;
    }
  } reset;
  int converted = 0;
  for (const auto& path : Saves()) {
    const std::string name = Utf8(path.filename());
    std::vector<uint8_t> file;
    {
      std::ifstream f(path, std::ios::binary);
      file.assign(std::istreambuf_iterator<char>(f), {});
    }
    rinkside::Buffer out;
    const rinkside::Result r = rinkside::upgrade(file.data(), file.size(), out);
    if (r == rinkside::Result::invalid) {
      REXLOG_WARN("[pwhl] {}: a save the PWHL layout converter cannot read ({} bytes), left as it is", name,
                  file.size());
      continue;
    }
    if (r != rinkside::Result::converted) continue;
    std::filesystem::path backup;
    if (!Backup(path, file.size(), &backup)) {
      REXLOG_WARN("[pwhl] {}: no backup could be made, left as it is", name);
      continue;
    }
    std::error_code ec;
    const auto temp = std::filesystem::path(path).concat(".new");
    std::ofstream(temp, std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    std::filesystem::rename(temp, path, ec);
    if (ec) {
      REXLOG_WARN("[pwhl] {}: the converted save could not be written ({})", name, ec.message());
      std::filesystem::remove(temp, ec);
      continue;
    }
    ++converted;
    REXLOG_INFO("[pwhl] {}: converted to the PWHL layout ({} -> {} bytes; the original is in {})", name, file.size(),
                out.size(), Utf8(backup));
  }
  return converted;
}

}  // namespace nhl::pwhl
