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
  std::string server = "http://127.0.0.1:8470";  // match server (and website)
  std::string token;                              // session; empty = logged out
  std::string username;
  std::string install_dir;  // folder holding nhllegacy.exe
  std::string last_iso;
  int stream_kbps = 6000;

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
    stream_kbps = j.value("stream_kbps", stream_kbps);
  }

  void Save() const {
    json j = {{"server", server},           {"token", token},
              {"username", username},       {"install_dir", install_dir},
              {"last_iso", last_iso},       {"stream_kbps", stream_kbps}};
    std::ofstream(Dir() / L"launcher.json") << j.dump(2);
  }
};

}  // namespace launcher
