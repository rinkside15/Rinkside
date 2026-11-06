#include "input_check.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <vector>

namespace packager {

namespace fs = std::filesystem;

namespace {

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string Name(const fs::path& p) { return Lower(PathText(p.filename())); }
std::string Ext(const fs::path& p) { return Lower(PathText(p.extension())); }

bool AnyOf(const std::string& s, std::initializer_list<const char*> list) {
  for (const char* item : list)
    if (s == item) return true;
  return false;
}

bool IsArchiveExt(const std::string& ext) { return AnyOf(ext, {".zip", ".7z", ".rar", ".gz", ".tar"}); }

bool IsPartialExt(const std::string& ext) {
  return AnyOf(ext, {".crdownload", ".part", ".partial", ".download", ".!ut", ".!qb", ".opdownload"});
}

// Disc images the builder reads directly (.xiso is the same XDVDFS layout).
bool IsIsoExt(const std::string& ext) { return AnyOf(ext, {".iso", ".xiso"}); }

// Image formats that need converting to a plain ISO first.
bool IsOtherImageExt(const std::string& ext) {
  return AnyOf(ext, {".cso", ".ciso", ".zso", ".chd", ".nrg", ".mdf", ".mds", ".cue", ".bin",
                     ".ccd", ".cdi", ".wbfs", ".rvz", ".wia", ".gcz", ".dmg", ".vhd", ".vhdx"});
}

std::string ReadHead(const fs::path& file, size_t bytes) {
  std::ifstream in(file, std::ios::binary);
  std::string data(bytes, '\0');
  in.read(data.data(), static_cast<std::streamsize>(bytes));
  data.resize(in ? bytes : static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
  return data;
}

bool StartsWith(std::string_view data, std::string_view magic) {
  return data.size() >= magic.size() && data.substr(0, magic.size()) == magic;
}

bool Contains(std::string_view data, std::string_view needle) {
  return data.find(needle) != std::string_view::npos;
}

// Errors decided from the first bytes of a file, kNone when nothing matched.
ErrorCode SniffMagic(std::string_view head) {
  if (StartsWith(head, "PK\x03\x04") || StartsWith(head, "7z\xBC\xAF\x27\x1C") ||
      StartsWith(head, "Rar!\x1A\x07"))
    return ErrorCode::kArchive;
  if (StartsWith(head, "CON ") || StartsWith(head, "LIVE") || StartsWith(head, "PIRS"))
    return ErrorCode::kGodPackage;
  if (StartsWith(head, "CISO") || StartsWith(head, "ZISO") || StartsWith(head, "MComprHD") ||
      StartsWith(head, "WBFS") || StartsWith(head, "RVZ\x01") || StartsWith(head, "WIA\x01") ||
      StartsWith(head, std::string_view("\x00\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x00", 12)))
    return ErrorCode::kOtherImageFormat;
  // Wii and GameCube disc headers: magic words at 0x18 / 0x1C.
  if (head.size() >= 0x20 && (head.substr(0x18, 4) == "\x5D\x1C\x9E\xA3" ||
                              head.substr(0x1C, 4) == "\xC2\x33\x9F\x3D"))
    return ErrorCode::kNintendoDump;
  if (StartsWith(head, "\x7F" "PS3") || StartsWith(head, std::string_view("SCE\0", 4)))  // PS3 PKG / SELF
    return ErrorCode::kPs3Dump;
  return ErrorCode::kNone;
}

std::vector<fs::directory_entry> List(const fs::path& dir) {
  std::vector<fs::directory_entry> out;
  std::error_code ec;
  for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::directory_iterator(); it.increment(ec))
    out.push_back(*it);
  return out;
}

bool HasEntry(const fs::path& dir, const char* lower_name) {
  for (const auto& e : List(dir))
    if (Name(e.path()) == lower_name) return true;
  return false;
}

fs::path Child(const fs::path& dir, const char* lower_name) {
  for (const auto& e : List(dir))
    if (Name(e.path()) == lower_name) return e.path();
  return {};
}

bool IsGameFolder(const fs::path& dir) {
  std::error_code ec;
  const fs::path xex = Child(dir, "default.xex");
  return !xex.empty() && fs::is_regular_file(xex, ec);
}

bool IsInstalledPort(const fs::path& dir) {
  return HasEntry(dir, "nhllegacy.exe") || HasEntry(dir, "rinkside.exe") ||
         HasEntry(dir, "rinkside launcher.exe");
}

// A Games on Demand tree: <title id>/00007000/<content file> (STFS "CON "/"LIVE" headers).
bool LooksLikeGod(const fs::path& dir, int depth) {
  for (const auto& e : List(dir)) {
    std::error_code ec;
    if (e.is_directory(ec)) {
      if (Name(e.path()) == "00007000" || Name(e.path()) == "00004000") return true;
      if (depth > 0 && LooksLikeGod(e.path(), depth - 1)) return true;
    } else if (e.path().extension().empty() &&
               SniffMagic(ReadHead(e.path(), 4)) == ErrorCode::kGodPackage) {
      return true;
    }
  }
  return false;
}

// Why a folder isn't usable (no default.xex, no disc image).
Error DiagnoseFolder(const fs::path& dir) {
  if (HasEntry(dir, "ps3_game") || HasEntry(dir, "param.sfo") || HasEntry(dir, "eboot.bin") ||
      HasEntry(dir, "ps3_disc.sfb"))
    return {ErrorCode::kPs3Dump, PathText(dir)};
  if (HasEntry(dir, "default.xbe")) return {ErrorCode::kOriginalXboxDump, PathText(dir)};
  if (HasEntry(dir, "system.cnf")) return {ErrorCode::kPlayStationDump, PathText(dir)};
  if (LooksLikeGod(dir, 2)) return {ErrorCode::kGodPackage, PathText(dir)};
  for (const auto& e : List(dir)) {
    const std::string ext = Ext(e.path());
    if (IsArchiveExt(ext)) return {ErrorCode::kArchive, "extract " + PathText(e.path().filename())};
    if (IsPartialExt(ext)) return {ErrorCode::kPartialDownload, PathText(e.path().filename())};
    if (IsOtherImageExt(ext)) return {ErrorCode::kOtherImageFormat, PathText(e.path().filename())};
  }
  return {ErrorCode::kFolderNoGame, PathText(dir)};
}

uint32_t Be32(std::string_view d, size_t at) {
  const auto* p = reinterpret_cast<const unsigned char*>(d.data() + at);
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

}  // namespace

std::string PathText(const fs::path& p) {
  const std::u8string u8 = p.u8string();
  return std::string(u8.begin(), u8.end());
}

bool ResolveInput(const fs::path& input, ResolvedInput& out, Error& err) {
  std::error_code ec;
  if (input.empty() || !fs::exists(input, ec)) {
    // A download that hasn't finished keeps a partial name next to where the ISO will be.
    for (const char* suffix : {".crdownload", ".part", ".partial", ".download"}) {
      fs::path partial = input;
      partial += suffix;
      if (!input.empty() && fs::exists(partial, ec)) {
        err = {ErrorCode::kPartialDownload, PathText(partial.filename())};
        return false;
      }
    }
    err = {ErrorCode::kInputMissing, PathText(input)};
    return false;
  }

  if (fs::is_directory(input, ec)) {
    if (IsGameFolder(input)) {
      out = {input, true, {}};
      return true;
    }
    if (IsInstalledPort(input)) {
      err = {ErrorCode::kInstalledPort, PathText(input)};
      return false;
    }
    std::vector<fs::path> images;
    std::vector<fs::path> game_folders;
    for (const auto& e : List(input)) {
      if (e.is_regular_file(ec) && IsIsoExt(Ext(e.path()))) images.push_back(e.path());
      if (e.is_directory(ec) && IsGameFolder(e.path())) game_folders.push_back(e.path());
    }
    if (images.size() == 1) {
      out = {images[0], false, "Using the disc image in that folder: " + PathText(images[0].filename())};
      return true;
    }
    if (images.size() > 1) {
      std::string names;
      for (size_t i = 0; i < images.size() && i < 4; ++i)
        names += (i ? ", " : "") + PathText(images[i].filename());
      if (images.size() > 4) names += ", ...";
      err = {ErrorCode::kFolderManyIsos, names};
      return false;
    }
    if (game_folders.size() == 1) {
      out = {game_folders[0], true, "Using the game folder inside it: " + PathText(game_folders[0])};
      return true;
    }
    if (game_folders.size() > 1) {
      std::string names;
      for (size_t i = 0; i < game_folders.size() && i < 4; ++i)
        names += (i ? ", " : "") + PathText(game_folders[i].filename());
      if (game_folders.size() > 4) names += ", ...";
      err = {ErrorCode::kFolderManyIsos, names};
      return false;
    }
    err = DiagnoseFolder(input);
    return false;
  }

  // A file.
  const std::string name = Name(input), ext = Ext(input);
  if (ext == ".xex") {
    out = {input.parent_path(), true, "Using the folder that default.xex is in"};
    if (name != "default.xex" || !IsGameFolder(input.parent_path())) {
      err = DiagnoseFolder(input.parent_path());
      return false;
    }
    return true;
  }
  if (ext == ".xbe") {
    err = {ErrorCode::kOriginalXboxDump, PathText(input)};
    return false;
  }
  if (name == "nhllegacy.exe" || name == "rinkside.exe" || name == "rinkside launcher.exe") {
    err = {ErrorCode::kInstalledPort, PathText(input)};
    return false;
  }
  if (IsPartialExt(ext)) {
    err = {ErrorCode::kPartialDownload, PathText(input.filename())};
    return false;
  }
  if (ext == ".pkg" || name == "param.sfo" || name == "eboot.bin") {
    err = {ErrorCode::kPs3Dump, PathText(input)};
    return false;
  }
  if (const ErrorCode magic = SniffMagic(ReadHead(input, 32)); magic != ErrorCode::kNone) {
    err = {magic, PathText(input.filename())};
    return false;
  }
  if (IsArchiveExt(ext)) {
    err = {ErrorCode::kArchive, PathText(input.filename())};
    return false;
  }
  out = {input, false, {}};
  return true;
}

Error DiagnoseImage(const fs::path& file) {
  std::error_code ec;
  const uint64_t size = fs::file_size(file, ec);
  const std::string text = PathText(file.filename());
  if (const ErrorCode magic = SniffMagic(ReadHead(file, 32)); magic != ErrorCode::kNone)
    return {magic, text};
  if (IsOtherImageExt(Ext(file))) return {ErrorCode::kOtherImageFormat, text};

  // ISO 9660 / UDF volume descriptors at sector 16 (0x8000), plus the directory records
  // that follow: PlayStation discs name themselves there.
  const std::string head = ReadHead(file, 4u << 20);
  const bool iso9660 = head.size() > 0x8006 && head.compare(0x8001, 5, "CD001") == 0;
  const bool udf = Contains(head, "BEA01") || Contains(head, "NSR02") || Contains(head, "NSR03");
  const std::string system_id = head.size() > 0x8028 ? head.substr(0x8008, 32) : std::string();
  if (Contains(system_id, "PS3") || Contains(head, "PS3_GAME") || Contains(head, "PS3VOLUME") ||
      Contains(head, "PS3_DISC.SFB"))
    return {ErrorCode::kPs3Dump, text};
  if (Contains(system_id, "PLAYSTATION") || Contains(head, "SYSTEM.CNF"))
    return {ErrorCode::kPlayStationDump, text};
  // An Xbox 360 dump is ~7-8 GB; anything with a plain DVD volume well short of that is
  // a regular DVD/PC image. A near-full-size one is more likely a damaged dump.
  if ((iso9660 || udf) && !ec && size < 4ull * 1024 * 1024 * 1024)
    return {ErrorCode::kPlainDvdImage, text};
  // Nothing recognisable and far too small for a disc: a cut-off download or copy.
  if (!ec && size < 100ull * 1024 * 1024)
    return {ErrorCode::kTruncated,
            "only " + std::to_string(size >> 20) + " MB - a full disc image is several GB"};
  return {ErrorCode::kNotXdvdfs, text};
}

XexIdentity ReadXexIdentity(std::string_view head) {
  XexIdentity id;
  if (head.size() < 0x18 || head.substr(0, 4) != "XEX2") return id;
  const uint32_t count = Be32(head, 0x14);
  for (uint32_t i = 0; i < count && 0x18 + size_t(i) * 8 + 8 <= head.size(); ++i) {
    const uint32_t key = Be32(head, 0x18 + i * 8);
    const uint32_t value = Be32(head, 0x18 + i * 8 + 4);
    if (key != 0x00040006) continue;  // execution info
    if (size_t(value) + 16 > head.size()) return id;
    id.version = Be32(head, value + 4);
    id.base_version = Be32(head, value + 8);
    id.title_id = Be32(head, value + 12);
    id.ok = true;
    return id;
  }
  return id;
}

}  // namespace packager
