// The game's own settings file, <install>\nhl_enhancements.ini (key=value lines,
// renderer/core/nhl_settings.h), which the in-game overlay also writes. The
// launcher sets the graphics keys there; the game reads them at startup.

#pragma once

#include <filesystem>
#include <fstream>
#include <map>
#include <string>

namespace launcher {

class GameSettings {
 public:
  explicit GameSettings(std::filesystem::path install_dir)
      : path_(std::move(install_dir) / L"nhl_enhancements.ini") {
    std::ifstream f(path_);
    for (std::string line; std::getline(f, line);) {
      const auto eq = line.find('=');
      if (eq != std::string::npos) kv_[line.substr(0, eq)] = line.substr(eq + 1);
    }
  }

  int Int(const std::string& key, int fallback) const {
    const auto it = kv_.find(key);
    if (it == kv_.end()) return fallback;
    try {
      return std::stoi(it->second);
    } catch (...) {
      return fallback;
    }
  }
  bool Bool(const std::string& key, bool fallback) const {
    const auto it = kv_.find(key);
    return it == kv_.end() ? fallback : it->second == "1" || it->second == "true";
  }

  std::string Str(const std::string& key, const std::string& fallback) const {
    const auto it = kv_.find(key);
    return it == kv_.end() ? fallback : it->second;
  }

  void Set(const std::string& key, int v) { kv_[key] = std::to_string(v); }
  void Set(const std::string& key, bool v) { kv_[key] = v ? "1" : "0"; }
  void Set(const std::string& key, const std::string& v) { kv_[key] = v; }

  // Rewrites the whole file, keeping keys the launcher doesn't know.
  bool Save() const {
    std::ofstream f(path_, std::ios::trunc);
    if (!f) return false;
    for (const auto& [k, v] : kv_) f << k << "=" << v << "\n";
    return bool(f);
  }

 private:
  std::filesystem::path path_;
  std::map<std::string, std::string> kv_;
};

}  // namespace launcher
