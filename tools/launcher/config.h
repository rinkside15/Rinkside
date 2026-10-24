// Launcher settings + session, persisted as JSON in
// %APPDATA%\NHLLegacyOnline\launcher.json.

#pragma once

#include <shlobj.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "http.h"

namespace launcher {

struct Config {
  std::string server = "http://127.0.0.1:8470";  // match server (and website); Blaze on the same host
  std::string token;                              // session; empty = logged out
  std::string username;
  std::string install_dir;  // folder holding nhllegacy.exe
  std::string last_iso;
  bool offline = false;  // "Play offline (no account)": skip sign-in until asked
  bool auto_rosters = true;  // keep the server's roster pack installed (Install tab)
  bool auto_update = true;   // install the server's release on start (off: a local build stays)

  static std::filesystem::path Dir() {
    PWSTR appdata = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
      dir = std::filesystem::path(appdata) / L"NHLLegacyOnline";
    }
    CoTaskMemFree(appdata);
    std::filesystem::create_directories(dir);
    return dir;
  }

  void Load() {
    std::ifstream in(Dir() / L"launcher.json");
    json j = json::parse(in, nullptr, false);
    if (!j.is_object()) return;
    server = j.value("server", server);
    token = j.value("token", token);
    username = j.value("username", username);
    install_dir = j.value("install_dir", install_dir);
    last_iso = j.value("last_iso", last_iso);
    offline = j.value("offline", offline);
    auto_rosters = j.value("auto_rosters", auto_rosters);
    auto_update = j.value("auto_update", auto_update);
  }

  void Save() const {
    json j = {{"server", server},           {"token", token},
              {"username", username},       {"install_dir", install_dir},
              {"last_iso", last_iso},       {"offline", offline},
              {"auto_rosters", auto_rosters}, {"auto_update", auto_update}};
    std::ofstream(Dir() / L"launcher.json") << j.dump(2);
  }
};

}  // namespace launcher
