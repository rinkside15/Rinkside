// Automatic updates: the server lists the current release in
// /updates/manifest.json (tools/deploy/publish_update.ps1); the launcher downloads
// the files whose SHA-256 differs from its own (gzip over HTTPS), checks them,
// and swaps them in: its own files beside it (the launcher itself included:
// renamed to .old while it runs, then restarted), and the game files of the
// payload into the install folder ("install" in the manifest).

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "http.h"
#include "rosterpack.h"

namespace launcher {

struct UpdateResult {
  std::string error;     // "" = fine (up to date, or updated)
  std::string version;   // the release now installed
  int changed = 0;       // files replaced
  bool restart = false;  // the launcher itself was replaced
};

// Percent-encodes a path for a URL ("NHL Legacy Online.exe" -> "NHL%20Legacy%20Online.exe").
inline std::string UrlPath(const std::string& path) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : path) {
    if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
      out += char(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

// SHA-256 of a file, cached by size and modification time (the game program is
// 100+ MB; hashing it on every start would be slow).
class HashCache {
 public:
  explicit HashCache(std::filesystem::path file) : file_(std::move(file)) {
    std::string raw;
    if (ReadAll(file_, &raw)) cache_ = json::parse(raw, nullptr, false);
    if (!cache_.is_object()) cache_ = json::object();
  }
  ~HashCache() { std::ofstream(file_) << cache_.dump(); }

  std::string Sha(const std::filesystem::path& p) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) return {};
    const auto stamp = std::to_string(std::filesystem::last_write_time(p, ec).time_since_epoch().count());
    const std::string key = Narrow(p.wstring());
    const json& hit = cache_[key];
    if (hit.is_object() && hit.value("size", uint64_t(0)) == size && hit.value("time", "") == stamp)
      return hit.value("sha", "");
    std::string data;
    if (!ReadAll(p, &data)) return {};
    const std::string sha = Sha256Hex(data);
    cache_[key] = {{"size", size}, {"time", stamp}, {"sha", sha}};
    return sha;
  }

 private:
  std::filesystem::path file_;
  json cache_;
};

inline bool WriteFileBytes(const std::filesystem::path& p, const std::string& data) {
  std::error_code ec;
  std::filesystem::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary);
  out.write(data.data(), std::streamsize(data.size()));
  return bool(out);
}

// The launcher's name before it became RinkSide.exe. Updates still carry it so
// those launchers update themselves; it then hands over to RinkSide.exe.
inline const wchar_t* kLegacyLauncher = L"NHL Legacy Online.exe";

inline std::filesystem::path SelfPath() {
  wchar_t buf[MAX_PATH];
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return buf;
}

// Removes what a previous self-update left behind (the old launcher, and the
// launcher under its old name).
inline void CleanOldFiles(const std::filesystem::path& dir) {
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(dir, ec))
    if (e.path().extension() == L".old") std::filesystem::remove(e.path(), ec);
  if (SelfPath().filename() != kLegacyLauncher) std::filesystem::remove(dir / kLegacyLauncher, ec);
}

// Brings the launcher folder (`app_dir`) and the game install (`install`, may be
// empty) up to the server's release. `progress` (0..1) is updated as it goes.
inline UpdateResult RunUpdate(const std::string& server, const std::filesystem::path& app_dir,
                              const std::filesystem::path& install, const std::filesystem::path& cache_file,
                              std::atomic<float>* progress) {
  UpdateResult r;
  HttpResult m = Request("GET", server, "/updates/manifest.json");
  if (m.status == 404) return r;  // the server publishes no updates
  if (!m.ok() || !m.body.is_object()) {
    r.error = m.error.empty() ? "no update information" : m.error;
    return r;
  }
  r.version = m.body.value("version", "");
  const json files = m.body.value("files", json::array());
  HashCache hashes(cache_file);
  const std::filesystem::path self = SelfPath();

  // 1. Download what differs, next to its target as <name>.new, checked.
  std::vector<std::pair<std::filesystem::path, std::filesystem::path>> staged;  // .new -> target
  int done = 0;
  for (const auto& f : files) {
    const std::string rel = f.value("path", ""), sha = f.value("sha256", "");
    if (progress) *progress = float(done++) / float(std::max<size_t>(files.size(), 1));
    if (!SafeRel(rel)) continue;
    if (Widen(rel) == kLegacyLauncher && self.filename() != kLegacyLauncher) continue;
    const std::filesystem::path target = app_dir / Widen(rel);
    if (hashes.Sha(target) == sha) continue;
    HttpResult d = Request("GET", server, "/updates/" + UrlPath(r.version + "/" + rel));
    if (!d.ok()) {
      r.error = "downloading " + rel + ": " + d.error;
      return r;
    }
    if (Sha256Hex(d.raw) != sha) {
      r.error = rel + " arrived damaged; try again";
      return r;
    }
    std::filesystem::path staged_file = target;
    staged_file += L".new";
    if (!WriteFileBytes(staged_file, d.raw)) {
      r.error = "can't write " + rel;
      return r;
    }
    staged.emplace_back(staged_file, target);
  }

  // 2. Swap them in. A running exe (this launcher) can be renamed, not overwritten.
  for (const auto& [from, to] : staged) {
    std::error_code same_ec;
    if (std::filesystem::equivalent(to, self, same_ec)) {
      std::filesystem::path old = to;
      old += L".old";
      MoveFileExW(to.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
      r.restart = true;
    }
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
      r.error = "can't replace " + Narrow(to.filename().wstring()) + " (close the game and try again)";
      return r;
    }
    ++r.changed;
  }

  // 3. The game program and its runtime: payload -> install folder.
  if (!install.empty()) {
    for (const auto& [from_rel, to_rel] : m.body.value("install", json::object()).items()) {
      if (!to_rel.is_string() || !SafeRel(from_rel) || !SafeRel(to_rel.get<std::string>())) continue;
      const std::filesystem::path from = app_dir / Widen(from_rel);
      const std::filesystem::path to = install / Widen(to_rel.get<std::string>());
      if (!std::filesystem::exists(from) || hashes.Sha(from) == hashes.Sha(to)) continue;
      std::filesystem::path tmp = to;
      tmp += L".new";
      std::error_code ec;
      std::filesystem::copy_file(from, tmp, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec || !MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        r.error = "can't update the game's " + to_rel.get<std::string>() + " (close the game and try again)";
        return r;
      }
      ++r.changed;
    }
  }
  if (progress) *progress = 1.0f;
  return r;
}

}  // namespace launcher
