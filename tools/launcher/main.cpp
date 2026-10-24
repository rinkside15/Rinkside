// RinkSide launcher (NHL Legacy online): account, install from your own ISO, play offline,
// play online (the game's own EA online mode against the community server, see
// src/online), stats.
//
// Layout it expects (release zip): launcher beside nhl-legacy-builder.exe
// (+ SDL3.dll); the game itself lives in the install folder the user picks.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include "tools/launcher/subprocess.h"
#include "tools/launcher/config.h"
#include "tools/launcher/game_settings.h"
#include "tools/launcher/http.h"
#include "tools/launcher/rosterpack.h"
#include "tools/launcher/updater.h"

namespace fs = std::filesystem;
using namespace launcher;
using Clock = std::chrono::steady_clock;

namespace {

Config g_cfg;
fs::path g_exe_dir;
SDL_Window* g_win = nullptr;

// ---------------------------------------------------------------- helpers --

fs::path ExeDir() {
  wchar_t buf[MAX_PATH];
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  return fs::path(buf).parent_path();
}

fs::path GamePath() { return fs::path(Widen(g_cfg.install_dir)) / L"nhllegacy.exe"; }
bool Installed() { return !g_cfg.install_dir.empty() && fs::exists(GamePath()); }

// Per-account save folder, so every account on this PC keeps its own progress.
fs::path SaveDir() {
  fs::path p = Config::Dir() / L"saves" / Widen(g_cfg.username.empty() ? "local" : g_cfg.username);
  fs::create_directories(p);
  return p;
}

// The community server's host: the match server (accounts, stats) and the
// Blaze server the game's online mode talks to run on the same machine.
std::string ServerHost() {
  URL_COMPONENTS uc{sizeof(uc)};
  wchar_t host[256] = {};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 255;
  std::wstring url = Widen(g_cfg.server);
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return {};
  return Narrow(host);
}

// Launches exe with extra environment variables; returns the process handle.
HANDLE Launch(const fs::path& exe, const std::wstring& args,
              const std::map<std::wstring, std::wstring>& env, std::string* error) {
  // Environment block: ours plus the overrides.
  std::map<std::wstring, std::wstring> merged;
  if (wchar_t* block = GetEnvironmentStringsW()) {
    for (wchar_t* p = block; *p; p += wcslen(p) + 1) {
      std::wstring kv = p;
      size_t eq = kv.find(L'=', 1);
      if (eq != std::wstring::npos) merged[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    FreeEnvironmentStringsW(block);
  }
  for (const auto& [k, v] : env) merged[k] = v;
  std::wstring envblock;
  for (const auto& [k, v] : merged) envblock += k + L"=" + v + L'\0';
  envblock += L'\0';

  std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT,
                      envblock.data(), exe.parent_path().c_str(), &si, &pi)) {
    *error = "couldn't start " + Narrow(exe.filename().wstring());
    return nullptr;
  }
  CloseHandle(pi.hThread);
  return pi.hProcess;
}

bool Running(HANDLE h) { return h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT; }

std::wstring GameArgs() {
  fs::path saves = SaveDir();
  return L"--user_data_root \"" + saves.wstring() + L"\"";
}

std::map<std::wstring, std::wstring> GameEnv() {
  return {{L"NHL_PROFILE_NAME", Widen(g_cfg.username.empty() ? "Player" : g_cfg.username)}};
}

// --------------------------------------------------------- async plumbing --

// A background job with a result the UI polls. Only one per slot at a time.
struct Job {
  std::mutex mu;
  bool busy = false;
  bool done = false;
  HttpResult result;

  void Run(std::function<HttpResult()> fn) {
    {
      std::lock_guard<std::mutex> lock(mu);
      if (busy) return;
      busy = true;
      done = false;
    }
    std::thread([this, fn] {
      HttpResult r = fn();
      std::lock_guard<std::mutex> lock(mu);
      result = std::move(r);
      busy = false;
      done = true;
    }).detach();
  }
  // Returns the finished result once, then clears it.
  std::optional<HttpResult> Take() {
    std::lock_guard<std::mutex> lock(mu);
    if (!done) return std::nullopt;
    done = false;
    return result;
  }
  bool Busy() {
    std::lock_guard<std::mutex> lock(mu);
    return busy;
  }
};

HttpResult Api(const std::string& method, const std::string& path, const json* body = nullptr) {
  return Request(method, g_cfg.server, path, body, g_cfg.token);
}

// ------------------------------------------------------------------ state --

std::string g_toast;  // one-line status/error under the header
Clock::time_point g_toast_at;
void Toast(const std::string& s) {
  g_toast = s;
  g_toast_at = Clock::now();
}

// Account screen.
char g_user[32] = {}, g_pass[64] = {};
Job g_auth_job;

// Install.
struct Install {
  std::mutex mu;
  std::string log;
  float progress = 0;  // 0..1
  std::atomic<bool> running{false};
  std::atomic<int> exit_code{-1};
} g_install;
char g_iso[512] = {}, g_install_to[512] = {};
std::mutex g_dialog_mu;
std::string g_dialog_iso, g_dialog_dir;  // results from SDL file dialogs (any thread)

// Online.
HANDLE g_proc = nullptr;

// Updates (updater.h): only a packaged release updates itself, not a dev tree.
Job g_update_job;
std::atomic<float> g_update_progress{0};
std::string g_update_note;  // shown in Settings

bool PackagedRelease() { return fs::exists(g_exe_dir / L"payload" / L"manifest.toml"); }

// The release this launcher folder holds, from payload\manifest.toml.
std::string ReleaseVersion() {
  std::string toml;
  if (!ReadAll(g_exe_dir / L"payload" / L"manifest.toml", &toml)) return "dev";
  const size_t at = toml.find("version");
  const size_t q1 = at == std::string::npos ? at : toml.find('"', at);
  const size_t q2 = q1 == std::string::npos ? q1 : toml.find('"', q1 + 1);
  return q2 == std::string::npos ? "?" : toml.substr(q1 + 1, q2 - q1 - 1);
}

void StartUpdate() {
  if (!PackagedRelease() || g_update_job.Busy() || Running(g_proc)) return;
  g_update_progress = 0;
  const fs::path install = g_cfg.install_dir.empty() ? fs::path() : fs::path(Widen(g_cfg.install_dir));
  g_update_job.Run([install] {
    UpdateResult u = RunUpdate(g_cfg.server, g_exe_dir, install, Config::Dir() / L"hashes.json", &g_update_progress);
    HttpResult r;
    r.status = u.error.empty() ? 200 : 0;
    r.error = u.error;
    r.body = json{{"version", u.version}, {"changed", u.changed}, {"restart", u.restart}};
    return r;
  });
}

// Polled every frame: reports the result, and restarts after a self-update.
bool FinishUpdate() {
  auto r = g_update_job.Take();
  if (!r) return false;
  if (!r->ok()) {
    g_update_note = "Update failed: " + r->error;
    Toast(g_update_note);
    return false;
  }
  const int changed = r->body.value("changed", 0);
  g_update_note = changed ? "Updated to " + r->body.value("version", "") : "Up to date";
  if (changed) Toast(g_update_note);
  if (!r->body.value("restart", false)) return false;
  std::string err;
  if (HANDLE h = Launch(SelfPath(), L"", {}, &err)) CloseHandle(h);
  return true;  // quit: the new launcher is starting
}

// Rosters.
Job g_roster_job;

// Players' photos and team logos: picture packs, synced in the background (the
// first download is big; afterwards only changed ones).
Job g_art_job;
std::atomic<int> g_art_done{0}, g_art_total{0};

void StartArtSync() {
  if (g_cfg.install_dir.empty() || !g_cfg.auto_rosters || g_art_job.Busy()) return;
  const fs::path install = Widen(g_cfg.install_dir);
  const std::string server = g_cfg.server;
  g_art_done = g_art_total = 0;
  g_art_job.Run([install, server] {
    HttpResult r;
    r.error = SyncArtPacks(server, install, &g_art_done, &g_art_total);
    r.status = r.error.empty() ? 200 : 0;
    return r;
  });
}

void FinishArtSync() {
  if (auto r = g_art_job.Take()) {
    if (!r->ok()) Toast("Photos and logos not updated: " + r->error);
    else if (g_art_total) Toast("Player photos and team logos are up to date");
  }
}

// A sign-in the server no longer accepts (another server, expired): back to the
// sign-in screen. Returns true when that happened.
bool SignedOut(const HttpResult& r) {
  if (r.status != 401) return false;
  g_cfg.token.clear();
  g_cfg.offline = false;
  g_cfg.Save();
  Toast("Please sign in to " + g_cfg.server + " again");
  return true;
}

// "Report a problem": the newest game log, sent to the server.
Job g_report_job;

fs::path NewestGameLog() {
  fs::path newest;
  fs::file_time_type when{};
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(fs::path(Widen(g_cfg.install_dir)) / L"logs", ec)) {
    if (e.path().extension() != L".log") continue;
    const auto t = e.last_write_time(ec);
    if (newest.empty() || t > when) newest = e.path(), when = t;
  }
  return newest;
}

void ReportProblemButton() {
  ImGui::BeginDisabled(g_report_job.Busy() || g_cfg.token.empty() || !Installed());
  if (ImGui::Button("Report a problem")) {
    const fs::path log = NewestGameLog();
    std::string text;
    if (log.empty() || !ReadAll(log, &text)) {
      Toast("No game log yet - play first, then report");
    } else {
      constexpr size_t kMax = 3 * 1024 * 1024;  // the end of the log is what matters
      if (text.size() > kMax) text.erase(0, text.size() - kMax);
      text = "launcher: user " + g_cfg.username + ", server " + g_cfg.server + ", log " +
             Narrow(log.filename().wstring()) + "\n" + text;
      g_report_job.Run([text] {
        return Request("POST", g_cfg.server, "/api/reports", nullptr, g_cfg.token, &text,
                       L"text/plain; charset=utf-8");
      });
    }
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::TextDisabled(g_report_job.Busy() ? "Sending..." : "Sends your last game's log to the server admins.");
  if (auto r = g_report_job.Take()) {
    if (!SignedOut(*r))
      Toast(r->ok() ? "Report sent (" + r->body.value("report", "") + ") - thanks!" : r->error);
  }
}

// Play buttons: rosters are brought up to date first (auto_rosters), then the game
// starts with these extra environment variables.
Job g_launch_job;
std::map<std::wstring, std::wstring> g_launch_env;
bool g_launch_online = false;

void StartGame(std::map<std::wstring, std::wstring> env, bool online) {
  g_launch_env = std::move(env);
  g_launch_online = online;
  const fs::path install = Widen(g_cfg.install_dir);
  const std::string server = g_cfg.server;
  const bool sync = g_cfg.auto_rosters;
  const std::string token = online ? g_cfg.token : std::string();
  g_launch_job.Run([install, server, sync, token] {
    HttpResult r;
    r.status = 200;
    bool updated = false;
    if (sync) r.error = SyncRosterPack(server, install, &updated);
    r.body = json{{"updated", updated}};
    // Online, the game proves the account with a game ticket (tunnel, Blaze sign-in).
    if (!token.empty()) {
      const json none = json::object();
      HttpResult t = Request("POST", server, "/api/game-ticket", &none, token);
      if (t.status == 401) return t;
      r.body["ticket"] = t.ok() ? t.body.value("ticket", "") : "";
    }
    return r;
  });
}

// Polled every frame by the Play / Online tabs: launches once the roster check is done.
void FinishGameStart() {
  auto r = g_launch_job.Take();
  if (!r) return;
  if (SignedOut(*r)) {
    Toast("Sign in again to play online");
    return;
  }
  if (const std::string ticket = r->body.value("ticket", ""); !ticket.empty())
    g_launch_env[L"NHL_ONLINE_TICKET"] = Widen(ticket);
  std::string note;
  if (!r->error.empty()) note = " (rosters not updated: " + r->error + ")";
  else if (r->body.value("updated", false)) note = " with the latest rosters";
  std::string err;
  HANDLE h = Launch(GamePath(), GameArgs(), g_launch_env, &err);
  if (!h) {
    Toast(err);
    return;
  }
  if (g_launch_online) {
    if (g_proc) CloseHandle(g_proc);
    g_proc = h;
    Toast("Game started" + note + " - go to Online Versus");
  } else {
    CloseHandle(h);
    Toast("Game started" + note);
  }
}

// Stats.
Job g_stats_job;
json g_stats;

// --------------------------------------------------------------- screens --

void Section(const char* title) {
  ImGui::Spacing();
  ImGui::TextDisabled("%s", title);
  ImGui::Separator();
  ImGui::Spacing();
}

void AccountScreen() {
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 30);
  ImGui::PushItemWidth(320);
  ImGui::TextUnformatted("Sign in to play online and keep your stats.");
  ImGui::Spacing();
  ImGui::InputText("Username", g_user, sizeof(g_user));
  ImGui::InputText("Password", g_pass, sizeof(g_pass), ImGuiInputTextFlags_Password);
  ImGui::PopItemWidth();
  ImGui::Spacing();
  const bool busy = g_auth_job.Busy();
  ImGui::BeginDisabled(busy || !g_user[0] || !g_pass[0]);
  auto submit = [](const char* path) {
    json body = {{"username", g_user}, {"password", g_pass}};
    std::string server = g_cfg.server;
    g_auth_job.Run([body, server, path] { return Request("POST", server, path, &body); });
  };
  if (ImGui::Button("Log in", ImVec2(150, 0))) submit("/api/login");
  ImGui::SameLine();
  if (ImGui::Button("Create account", ImVec2(160, 0))) submit("/api/register");
  ImGui::EndDisabled();
  if (busy) ImGui::TextDisabled("Contacting %s ...", g_cfg.server.c_str());
  ImGui::Spacing();
  if (ImGui::Button("Play offline (no account)", ImVec2(318, 0))) {
    g_cfg.offline = true;
    g_cfg.Save();
  }
  ImGui::TextDisabled("You can sign in later from the Online tab.");
  if (auto r = g_auth_job.Take()) {
    if (r->ok()) {
      g_cfg.token = r->body.value("token", "");
      g_cfg.username = r->body.value("username", g_user);
      g_cfg.offline = false;
      g_cfg.Save();
      std::memset(g_pass, 0, sizeof(g_pass));
      Toast("Signed in as " + g_cfg.username);
    } else {
      Toast(r->error);
    }
  }
  ImGui::Spacing();
  static char server[256] = {};
  if (!server[0]) std::snprintf(server, sizeof(server), "%s", g_cfg.server.c_str());
  ImGui::SetNextItemWidth(320);
  if (ImGui::InputText("Server", server, sizeof(server))) {
    g_cfg.server = server;
    g_cfg.Save();
  }
}

// Graphics options, written to the game's settings file (game_settings.h) and
// applied the next time the game starts. The in-game overlay (F1) edits the same
// file, so the file is re-read every couple of seconds.
void GraphicsSection() {
  Section("GRAPHICS");
  static std::optional<GameSettings> settings;
  static std::string loaded_for;
  static Clock::time_point loaded_at;
  if (!settings || loaded_for != g_cfg.install_dir || Clock::now() - loaded_at > std::chrono::seconds(2)) {
    settings.emplace(fs::path(Widen(g_cfg.install_dir)));
    loaded_for = g_cfg.install_dir;
    loaded_at = Clock::now();
  }
  GameSettings& s = *settings;
  bool changed = false;
  const float label_x = 170, combo_w = 300;
  auto label = [&](const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(label_x);
    ImGui::SetNextItemWidth(combo_w);
  };

  // Frame rate (src/frame_pacing.cpp): 0 = the game's own 30/60, -1 = uncapped.
  static const int kCaps[] = {0, 60, 120, 144, 165, 240, -1};
  static const char* const kCapNames[] = {"Game default (30 / 60)", "60 fps", "120 fps", "144 fps",
                                          "165 fps", "240 fps", "Uncapped"};
  int cap = 0;
  for (int i = 0; i < IM_ARRAYSIZE(kCaps); ++i)
    if (kCaps[i] == s.Int("fps_cap", 0)) cap = i;
  label("Frame rate");
  if (ImGui::Combo("##fps", &cap, kCapNames, IM_ARRAYSIZE(kCapNames))) {
    s.Set("fps_cap", kCaps[cap]);
    changed = true;
  }

  // Display: borderless fullscreen at the monitor's resolution, or a window.
  int display = s.Bool("fullscreen", false) ? 1 : 0;
  static const char* const kDisplays[] = {"Windowed", "Fullscreen (borderless)"};
  label("Display");
  if (ImGui::Combo("##display", &display, kDisplays, IM_ARRAYSIZE(kDisplays))) {
    s.Set("fullscreen", display == 1);
    changed = true;
  }

  // Window size: common 16:9 sizes that fit this screen.
  struct Size { int w, h; const char* name; };
  static const Size kSizes[] = {{1280, 720, "1280 x 720"},   {1600, 900, "1600 x 900"},
                                {1920, 1080, "1920 x 1080"}, {2560, 1440, "2560 x 1440"},
                                {3840, 2160, "3840 x 2160"}};
  int screen_w = 7680, screen_h = 4320;
  if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(g_win))) {
    screen_w = m->w;
    screen_h = m->h;
  }
  const int cur_w = s.Int("window_width", 1920), cur_h = s.Int("window_height", 1080);
  ImGui::BeginDisabled(display == 1);
  label("Window size");
  char preview[32];
  std::snprintf(preview, sizeof(preview), "%d x %d", cur_w, cur_h);
  if (ImGui::BeginCombo("##size", preview)) {
    for (const Size& sz : kSizes) {
      if (sz.w > screen_w || sz.h > screen_h) continue;
      if (ImGui::Selectable(sz.name, sz.w == cur_w && sz.h == cur_h)) {
        s.Set("window_width", sz.w);
        s.Set("window_height", sz.h);
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();

  // Render resolution: the game draws at the console's 1280x720; 2x supersampling
  // draws at 2560x1440 and scales down (sharper, ~4x the GPU work). Capped at 2x
  // (renderer/core/nhl_settings.h).
  int render = s.Int("supersampling", 1) >= 2 ? 1 : 0;
  static const char* const kRenders[] = {"720p (console native)", "1440p (sharper, needs a stronger GPU)"};
  label("Render resolution");
  if (ImGui::Combo("##render", &render, kRenders, IM_ARRAYSIZE(kRenders))) {
    s.Set("supersampling", render + 1);
    changed = true;
  }

  if (changed) {
    if (s.Save()) Toast(Running(g_proc) ? "Saved - restart the game to apply" : "Saved");
    else Toast("Couldn't save the game's settings (is the install folder writable?)");
    loaded_at = Clock::now();
  }
  ImGui::TextDisabled("Applied when the game starts. The game speed doesn't change with the frame rate.");
}

void PlayTab() {
  Section("PLAY");
  if (!Installed()) {
    ImGui::TextWrapped("The game isn't installed yet. Go to Install and pick your NHL Legacy ISO.");
    return;
  }
  const bool running = Running(g_proc);
  ImGui::BeginDisabled(running || g_launch_job.Busy());
  if (ImGui::Button("Play offline", ImVec2(220, 44))) StartGame(GameEnv(), false);
  ImGui::EndDisabled();
  if (g_launch_job.Busy()) ImGui::TextDisabled("Checking for new rosters...");
  FinishGameStart();
  ImGui::SameLine();
  ImGui::TextDisabled("Saves are kept per account.");
  ImGui::Spacing();
  ImGui::TextDisabled("Frame rate and resolution: Settings tab.");
}

// Online and Stats need an account; offline mode shows this instead.
bool NeedsAccount() {
  if (!g_cfg.token.empty()) return false;
  Section("ONLINE");
  ImGui::TextWrapped("Playing online and keeping stats needs an account.");
  if (ImGui::Button("Sign in or create an account", ImVec2(300, 0))) {
    g_cfg.offline = false;
    g_cfg.Save();
  }
  return true;
}

void OnlineTab() {
  if (NeedsAccount()) return;
  Section("PLAY ONLINE");
  if (!Installed()) {
    ImGui::TextWrapped("The game isn't installed yet. Go to Install and pick your NHL Legacy ISO.");
    return;
  }
  ImGui::TextWrapped(
      "Online runs inside the game: start it here, then pick Online Versus in the game's menu "
      "(Ranked Quick Match, or create / browse games). Both players run their own copy of the "
      "game and stay in sync with the game's own netcode. Players are only matched with "
      "someone who has the same rosters.");
  ImGui::Spacing();
  const bool running = Running(g_proc);
  ImGui::BeginDisabled(running || g_launch_job.Busy());
  if (ImGui::Button("Play online", ImVec2(220, 44))) {
    auto env = GameEnv();
    env[L"NHL_ONLINE"] = L"1";
    env[L"NHL_ONLINE_SERVER"] = Widen(ServerHost());
    // Peer traffic through the server's game tunnel: no router setup for anyone.
    env[L"NHL_ONLINE_TUNNEL"] = Widen(ServerHost()) + L":47801";
    // Connection details in the game's log, for "Report a problem".
    env[L"NHL_ONLINE_TRACE"] = L"1";
    StartGame(std::move(env), true);
  }
  ImGui::EndDisabled();
  if (g_launch_job.Busy()) ImGui::TextDisabled("Checking for new rosters...");
  FinishGameStart();
  ImGui::SameLine();
  ImGui::TextDisabled(running ? "The game is running." : "Server: %s", ServerHost().c_str());
  Section("TROUBLE CONNECTING?");
  ImGui::TextWrapped("Close the game and click Play online again. If it keeps happening, report it "
                     "right after it happens:");
  ReportProblemButton();
}

void InstallTab() {
  Section("INSTALL FROM YOUR OWN DISC IMAGE");
  ImGui::TextWrapped(
      "Pick a raw .iso dump of your NHL Legacy disc. The installer checks it is the supported "
      "version, extracts it and sets up the PC port (about 10 GB).");
  ImGui::Spacing();
  {
    std::lock_guard<std::mutex> lock(g_dialog_mu);
    if (!g_dialog_iso.empty()) {
      std::snprintf(g_iso, sizeof(g_iso), "%s", g_dialog_iso.c_str());
      g_dialog_iso.clear();
    }
    if (!g_dialog_dir.empty()) {
      std::snprintf(g_install_to, sizeof(g_install_to), "%s", g_dialog_dir.c_str());
      g_dialog_dir.clear();
    }
  }
  const bool running = g_install.running;
  ImGui::BeginDisabled(running);
  ImGui::SetNextItemWidth(460);
  ImGui::InputText("##iso", g_iso, sizeof(g_iso));
  ImGui::SameLine();
  if (ImGui::Button("Choose ISO...")) {
    static const SDL_DialogFileFilter filters[] = {{"Disc image", "iso"}};
    SDL_ShowOpenFileDialog(
        [](void*, const char* const* files, int) {
          if (files && files[0]) {
            std::lock_guard<std::mutex> lock(g_dialog_mu);
            g_dialog_iso = files[0];
          }
        },
        nullptr, g_win, filters, 1, nullptr, false);
  }
  ImGui::SetNextItemWidth(460);
  ImGui::InputText("##dir", g_install_to, sizeof(g_install_to));
  ImGui::SameLine();
  if (ImGui::Button("Install folder...")) {
    SDL_ShowOpenFolderDialog(
        [](void*, const char* const* files, int) {
          if (files && files[0]) {
            std::lock_guard<std::mutex> lock(g_dialog_mu);
            g_dialog_dir = files[0];
          }
        },
        nullptr, g_win, nullptr, false);
  }
  ImGui::Spacing();
  ImGui::BeginDisabled(!g_iso[0] || !g_install_to[0]);
  if (ImGui::Button("Install", ImVec2(160, 40))) {
    g_install.running = true;
    g_install.exit_code = -1;
    g_install.progress = 0;
    {
      std::lock_guard<std::mutex> lock(g_install.mu);
      g_install.log.clear();
    }
    std::string iso = g_iso, dir = g_install_to;
    std::thread([iso, dir] {
      Subprocess proc;
      fs::path builder = g_exe_dir / L"nhl-legacy-builder.exe";
      std::wstring cmd = L"\"" + builder.wstring() + L"\" install --iso \"" + Widen(iso) +
                         L"\" --out \"" + Widen(dir) + L"\"";
      if (!proc.Start(cmd)) {
        std::lock_guard<std::mutex> lock(g_install.mu);
        g_install.log = "Couldn't start nhl-legacy-builder.exe (it must sit next to the launcher).\n";
        g_install.running = false;
        return;
      }
      char buf[512];
      std::string line;
      for (size_t n; (n = proc.Read(buf, sizeof(buf))) > 0;) {
        for (size_t i = 0; i < n; ++i) {
          char c = buf[i];
          if (c == '\r' || c == '\n') {
            // "  12.3%  ..." progress lines are redrawn with \r; keep them out of the log.
            float pct;
            if (std::sscanf(line.c_str(), " %f%%", &pct) == 1) {
              g_install.progress = pct / 100.0f;
            } else if (!line.empty()) {
              std::lock_guard<std::mutex> lock(g_install.mu);
              g_install.log += line + "\n";
            }
            line.clear();
          } else {
            line += c;
          }
        }
      }
      proc.Stop();
      g_install.exit_code = 0;
      g_install.running = false;
    }).detach();
  }
  ImGui::EndDisabled();
  ImGui::EndDisabled();
  if (running || g_install.progress > 0) {
    ImGui::SameLine();
    ImGui::ProgressBar(g_install.progress, ImVec2(300, 0));
  }
  if (!running && g_install.exit_code == 0) {
    fs::path game = fs::path(Widen(g_install_to)) / L"nhllegacy.exe";
    if (fs::exists(game) && g_cfg.install_dir != g_install_to) {
      g_cfg.install_dir = g_install_to;
      g_cfg.last_iso = g_iso;
      g_cfg.Save();
      Toast("Installed - you're ready to play");
      if (g_cfg.auto_rosters) {  // a fresh install gets the server's rosters right away
        const fs::path install = Widen(g_cfg.install_dir);
        g_roster_job.Run([install] {
          HttpResult r;
          r.status = 200;
          r.error = SyncRosterPack(g_cfg.server, install);
          if (!r.error.empty()) r.status = 0;
          return r;
        });
        StartArtSync();
      }
    }
  }
  {
    std::lock_guard<std::mutex> lock(g_install.mu);
    if (!g_install.log.empty()) {
      ImGui::BeginChild("log", ImVec2(0, 180), ImGuiChildFlags_Borders);
      ImGui::TextUnformatted(g_install.log.c_str());
      ImGui::SetScrollHereY(1.0f);
      ImGui::EndChild();
    }
  }
  Section("CURRENT INSTALL");
  ImGui::TextUnformatted(Installed() ? g_cfg.install_dir.c_str() : "not installed");
  ImGui::Spacing();
  ImGui::TextWrapped("Already installed somewhere? Put that folder (the one with nhllegacy.exe) in "
                     "the install folder box above and click:");
  if (ImGui::Button("Use existing install")) {
    if (fs::exists(fs::path(Widen(g_install_to)) / L"nhllegacy.exe")) {
      g_cfg.install_dir = g_install_to;
      g_cfg.Save();
      Toast("Using " + g_cfg.install_dir);
    } else {
      Toast("No nhllegacy.exe in that folder");
    }
  }
  if (!Installed()) return;
  Section("ROSTERS");
  const fs::path install = Widen(g_cfg.install_dir);
  const std::string pack = InstalledPack(install);
  ImGui::Text("In use: %s", pack.empty() ? "the game's own (2014-15)" : pack.c_str());
  ImGui::TextWrapped(
      "The community server's rosters (current players, ratings and team names), built from your "
      "own game files. They stay up to date on their own: the launcher checks for new ones each "
      "time you play. Online, you're matched with players who have the same rosters.");
  ImGui::BeginDisabled(g_roster_job.Busy() || Running(g_proc));
  if (ImGui::Button("Get the latest rosters", ImVec2(220, 0))) {
    g_cfg.auto_rosters = true;
    g_cfg.Save();
    g_roster_job.Run([install] {
      HttpResult r = Request("GET", g_cfg.server, "/rosters/latest.nhlpack");
      if (r.status == 404) r.error = "the server has no rosters to offer";
      if (!r.ok()) return r;
      r.error = ApplyRosterPack(r.raw, install);
      if (!r.error.empty()) r.status = 0;
      return r;
    });
  }
  ImGui::SameLine();
  if (ImGui::Button("Use the game's own rosters") && !pack.empty()) {
    RemoveRosterPack(install);
    g_cfg.auto_rosters = false;  // until "Get the latest rosters" again
    g_cfg.Save();
    Toast("Back to the game's own rosters (automatic updates off)");
  }
  ImGui::EndDisabled();
  if (g_roster_job.Busy()) ImGui::TextDisabled("Downloading rosters...");
  if (auto r = g_roster_job.Take()) {
    Toast(r->ok() ? "Rosters installed: " + InstalledPack(install) : r->error);
  }
}

void StatsTab() {
  if (NeedsAccount()) return;
  Section("YOUR STATS");
  static bool loaded = false;
  if (!loaded && !g_stats_job.Busy()) {
    std::string path = "/api/players/" + g_cfg.username;
    g_stats_job.Run([path] { return Api("GET", path); });
    loaded = true;
  }
  if (auto r = g_stats_job.Take()) {
    if (r->ok()) g_stats = r->body;
    else if (!SignedOut(*r)) Toast(r->error);
  }
  if (g_stats.is_object()) {
    auto stat = [](const char* label, int v) {
      ImGui::BeginGroup();
      ImGui::Text("%d", v);
      ImGui::TextDisabled("%s", label);
      ImGui::EndGroup();
      ImGui::SameLine(0, 40);
    };
    stat("Rating", g_stats.value("rating", 0));
    stat("Games", g_stats.value("games", 0));
    stat("Wins", g_stats.value("wins", 0));
    stat("Losses", g_stats.value("losses", 0));
    stat("Goals for", g_stats.value("goals_for", 0));
    stat("Goals against", g_stats.value("goals_against", 0));
    ImGui::NewLine();
    Section("RECENT GAMES");
    for (const auto& m : g_stats.value("recent", json::array())) {
      const bool host = m.value("host", "") == g_cfg.username;
      const json mine = m[host ? "host_score" : "guest_score"];
      const json theirs = m[host ? "guest_score" : "host_score"];
      ImGui::Text("%s  vs %-16s %s-%s  %s", m.value("mode", "") == "ranked_versus" ? "Ranked" : "Versus",
                  m.value(host ? "guest" : "host", "").c_str(),
                  mine.is_number() ? std::to_string(mine.get<int>()).c_str() : "-",
                  theirs.is_number() ? std::to_string(theirs.get<int>()).c_str() : "-",
                  m.value("status", "").c_str());
    }
  }
  ImGui::Spacing();
  if (ImGui::Button("Refresh")) loaded = false;
  ImGui::SameLine();
  if (ImGui::Button("Open leaderboard website")) {
    ShellExecuteW(nullptr, L"open", Widen(g_cfg.server).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
}

// Friends: added by username here; in the game they show up under Play a Friend
// (invites go through the server's game tunnel, src/online).
Job g_friends_job, g_friend_action_job;
json g_friends;
Clock::time_point g_friends_at;

void FriendAction(const std::string& method, const std::string& name) {
  if (g_friend_action_job.Busy()) return;
  g_friend_action_job.Run([method, name] {
    if (method == "DELETE") return Api("DELETE", "/api/friends/" + name);
    const json body = {{"username", name}};
    return Api("POST", "/api/friends", &body);
  });
}

// Polled every frame while signed in: the list every 15 s on the Friends tab, every
// minute elsewhere, so a new friend request shows up (a notice, "Friends (1)").
void PollFriends(bool on_tab) {
  if (g_cfg.token.empty()) return;
  const auto every = on_tab ? std::chrono::seconds(15) : std::chrono::seconds(60);
  if ((Clock::now() - g_friends_at > every || g_friends.is_null()) && !g_friends_job.Busy()) {
    g_friends_job.Run([] { return Api("GET", "/api/friends"); });
    g_friends_at = Clock::now();
  }
  if (auto r = g_friends_job.Take()) {
    if (r->ok()) {
      static std::set<std::string> known;
      static bool first = true;
      for (const auto& n : r->body.value("incoming", json::array())) {
        const std::string who = n.is_string() ? n.get<std::string>() : "";
        if (known.insert(who).second && !first && !on_tab) Toast(who + " sent you a friend request (Friends tab)");
      }
      first = false;
      g_friends = r->body;
    } else if (on_tab && !SignedOut(*r)) {
      Toast(r->error);
    }
  }
}

int IncomingRequests() {
  return g_friends.is_object() ? int(g_friends.value("incoming", json::array()).size()) : 0;
}

void FriendsTab() {
  if (NeedsAccount()) return;
  PollFriends(true);
  if (auto r = g_friend_action_job.Take()) {
    if (!r->ok()) {
      if (!SignedOut(*r)) Toast(r->error);
    } else if (r->body.value("status", "") == "requested") {
      Toast("Friend request sent");
    }
    g_friends_at = {};  // refresh now
  }

  Section("ADD A FRIEND");
  static char name[32] = {};
  ImGui::SetNextItemWidth(260);
  const bool enter = ImGui::InputTextWithHint("##friend", "Their RinkSide username", name, sizeof(name),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  if ((ImGui::Button("Send request") || enter) && name[0]) {
    FriendAction("POST", name);
    name[0] = 0;
  }

  const json incoming = g_friends.is_object() ? g_friends.value("incoming", json::array()) : json::array();
  if (!incoming.empty()) {
    Section("FRIEND REQUESTS");
    for (const auto& n : incoming) {
      const std::string who = n.get<std::string>();
      ImGui::PushID(who.c_str());
      ImGui::Text("%-16s", who.c_str());
      ImGui::SameLine(200);
      if (ImGui::SmallButton("Accept")) FriendAction("POST", who);
      ImGui::SameLine();
      if (ImGui::SmallButton("Decline")) FriendAction("DELETE", who);
      ImGui::PopID();
    }
  }

  Section("FRIENDS");
  const json friends = g_friends.is_object() ? g_friends.value("friends", json::array()) : json::array();
  if (friends.empty()) ImGui::TextDisabled("No friends yet. Add one above with their username.");
  for (const auto& f : friends) {
    const std::string who = f.value("username", "");
    ImGui::PushID(who.c_str());
    ImGui::Text("%-16s", who.c_str());
    ImGui::SameLine(200);
    if (f.value("online", false)) ImGui::TextColored(ImVec4(0.40f, 0.85f, 0.40f, 1), "in the game");
    else ImGui::TextDisabled("offline");
    ImGui::SameLine(340);
    if (ImGui::SmallButton("Remove")) FriendAction("DELETE", who);
    ImGui::PopID();
  }

  const json outgoing = g_friends.is_object() ? g_friends.value("outgoing", json::array()) : json::array();
  if (!outgoing.empty()) {
    Section("SENT REQUESTS");
    for (const auto& n : outgoing) {
      const std::string who = n.get<std::string>();
      ImGui::PushID(who.c_str());
      ImGui::Text("%-16s", who.c_str());
      ImGui::SameLine(200);
      ImGui::TextDisabled("waiting");
      ImGui::SameLine(340);
      if (ImGui::SmallButton("Cancel")) FriendAction("DELETE", who);
      ImGui::PopID();
    }
  }

  Section("PLAYING A FRIEND");
  ImGui::TextWrapped(
      "Both of you: Play online, then Online Versus. The host picks Play a Friend and, on the "
      "team screen, presses the right stick to invite. The friend gets a box in their game: "
      "press A to join.");
  ImGui::Spacing();
  if (ImGui::Button("Refresh")) g_friends_at = {};
}

void SettingsTab() {
  Section("SETTINGS");
  static char server[256] = {};
  static bool init = false;
  if (!init) {
    std::snprintf(server, sizeof(server), "%s", g_cfg.server.c_str());
    init = true;
  }
  ImGui::SetNextItemWidth(360);
  ImGui::InputText("Server", server, sizeof(server));
  if (ImGui::Button("Save")) {
    if (g_cfg.server != server) {
      // Accounts live on a server: a sign-in from the old one is not valid here.
      g_cfg.server = server;
      g_cfg.token.clear();
      g_cfg.offline = false;
      g_cfg.Save();
      Toast("Server changed - sign in (or create your account) on " + g_cfg.server);
    } else {
      g_cfg.Save();
      Toast("Settings saved");
    }
  }
  if (Installed()) GraphicsSection();
  Section("VERSION");
  ImGui::Text("RinkSide %s", ReleaseVersion().c_str());
  if (PackagedRelease()) {
    ImGui::SameLine();
    ImGui::BeginDisabled(g_update_job.Busy() || Running(g_proc));
    if (ImGui::Button("Check for updates")) StartUpdate();
    ImGui::EndDisabled();
    if (!g_update_note.empty()) ImGui::TextDisabled("%s", g_update_note.c_str());
    // Off keeps a locally built game/launcher copied into this folder; "Check for
    // updates" still installs the server's release on demand.
    if (ImGui::Checkbox("Update automatically when the launcher starts", &g_cfg.auto_update)) g_cfg.Save();
  }
  Section("ACCOUNT");
  if (g_cfg.token.empty()) {
    ImGui::TextUnformatted("Playing offline (no account).");
    if (ImGui::Button("Sign in")) {
      g_cfg.offline = false;
      g_cfg.Save();
    }
  } else {
    ImGui::Text("Signed in as %s", g_cfg.username.c_str());
    if (ImGui::Button("Sign out")) {
      // Ends the sign-in on the server too (fire and forget: signed out here either way).
      const std::string server = g_cfg.server, token = g_cfg.token;
      std::thread([server, token] {
        const json body = json::object();
        Request("POST", server, "/api/logout", &body, token);
      }).detach();
      g_cfg.token.clear();
      g_cfg.Save();
      return;
    }
    // A new password signs out every other PC; this one gets a fresh sign-in.
    static Job password_job;
    static char current[64] = {}, fresh[64] = {}, again[64] = {};
    ImGui::Spacing();
    ImGui::TextDisabled("Change password");
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##pw_now", "Current password", current, sizeof(current), ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##pw_new", "New password (8+ characters)", fresh, sizeof(fresh),
                             ImGuiInputTextFlags_Password);
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##pw_again", "New password again", again, sizeof(again), ImGuiInputTextFlags_Password);
    ImGui::BeginDisabled(password_job.Busy() || !current[0] || !fresh[0]);
    if (ImGui::Button("Change password")) {
      if (std::strcmp(fresh, again) != 0) {
        Toast("The new passwords don't match");
      } else {
        const json body = {{"password", std::string(current)}, {"new_password", std::string(fresh)}};
        password_job.Run([body] { return Api("POST", "/api/password", &body); });
      }
    }
    ImGui::EndDisabled();
    if (auto r = password_job.Take()) {
      if (r->ok()) {
        g_cfg.token = r->body.value("token", "");
        g_cfg.Save();
        current[0] = fresh[0] = again[0] = 0;
        Toast("Password changed - every other PC is signed out");
      } else if (!SignedOut(*r)) {
        Toast(r->error);
      }
    }
  }
}

void ApplyStyle() {
  ImGuiStyle& s = ImGui::GetStyle();
  ImGui::StyleColorsDark();
  s.WindowRounding = 0;
  s.FrameRounding = 6;
  s.GrabRounding = 6;
  s.TabRounding = 6;
  s.FramePadding = ImVec2(12, 7);
  s.ItemSpacing = ImVec2(10, 9);
  ImVec4* c = s.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.05f, 0.08f, 0.13f, 1);
  c[ImGuiCol_ChildBg] = ImVec4(0.08f, 0.12f, 0.19f, 1);
  c[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.16f, 0.24f, 1);
  c[ImGuiCol_Button] = ImVec4(0.18f, 0.48f, 0.80f, 1);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.25f, 0.58f, 0.92f, 1);
  c[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.40f, 0.70f, 1);
  c[ImGuiCol_Tab] = ImVec4(0.10f, 0.16f, 0.24f, 1);
  c[ImGuiCol_TabHovered] = ImVec4(0.25f, 0.58f, 0.92f, 1);
  c[ImGuiCol_TabSelected] = ImVec4(0.18f, 0.48f, 0.80f, 1);
  c[ImGuiCol_Separator] = ImVec4(0.16f, 0.24f, 0.34f, 1);
}

}  // namespace

int main(int argc, char** argv) {
  g_exe_dir = ExeDir();
  // Headless: --apply-roster-pack <pack> <install folder> (scripts, tests).
  if (argc == 4 && std::string(argv[1]) == "--apply-roster-pack") {
    std::string pack;
    std::string err = ReadAll(fs::u8path(argv[2]), &pack) ? ApplyRosterPack(pack, fs::u8path(argv[3]))
                                                          : "can't read the pack";
    if (!err.empty()) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Roster pack", err.c_str(), nullptr);
    return err.empty() ? 0 : 1;
  }
  // The launcher under its old name, updated: RinkSide.exe (which the same update
  // brought) takes over and removes this one.
  if (SelfPath().filename() == kLegacyLauncher && fs::exists(g_exe_dir / L"RinkSide.exe")) {
    std::string err;
    if (HANDLE h = Launch(g_exe_dir / L"RinkSide.exe", L"", {}, &err)) {
      CloseHandle(h);
      return 0;
    }
  }
  // First run: the release zip's server.txt names the community server.
  if (!fs::exists(Config::Dir() / L"launcher.json")) {
    std::ifstream in(g_exe_dir / L"server.txt");
    std::string server;
    if (std::getline(in, server) && !server.empty()) g_cfg.server = server;
  }
  g_cfg.Load();
  if (!g_cfg.install_dir.empty()) std::snprintf(g_install_to, sizeof(g_install_to), "%s", g_cfg.install_dir.c_str());
  else std::snprintf(g_install_to, sizeof(g_install_to), "%s", Narrow((g_exe_dir / L"NHL Legacy").wstring()).c_str());
  std::snprintf(g_iso, sizeof(g_iso), "%s", g_cfg.last_iso.c_str());
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  // The launcher a self-update replaced; it may still be closing for a moment.
  std::thread([] {
    for (int i = 0; i < 10; ++i, Sleep(1000)) CleanOldFiles(g_exe_dir);
  }).detach();
  if (g_cfg.auto_update) StartUpdate();
  StartArtSync();

  if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
  SDL_Window* win = SDL_CreateWindow("RinkSide", 900, 640, SDL_WINDOW_RESIZABLE);
  g_win = win;
  SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
  SDL_SetRenderVSync(ren, 1);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  const char* font = "C:\\Windows\\Fonts\\segoeui.ttf";
  if (fs::exists(font)) io.Fonts->AddFontFromFileTTF(font, 18.0f);
  ApplyStyle();
  ImGui_ImplSDL3_InitForSDLRenderer(win, ren);
  ImGui_ImplSDLRenderer3_Init(ren);

  bool quit = false;
  while (!quit) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      ImGui_ImplSDL3_ProcessEvent(&e);
      if (e.type == SDL_EVENT_QUIT) quit = true;
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PushFont(nullptr, 28.0f);
    ImGui::TextUnformatted("Rink");
    ImGui::SameLine(0, 0);
    ImGui::TextColored(ImVec4(0.31f, 0.70f, 1, 1), "Side");
    ImGui::PopFont();
    if (!g_cfg.token.empty()) {
      ImGui::SameLine(ImGui::GetWindowWidth() - 200);
      ImGui::TextDisabled("%s", g_cfg.username.c_str());
    }
    if (FinishUpdate()) quit = true;
    FinishArtSync();
    if (g_update_job.Busy()) {
      ImGui::TextColored(ImVec4(0.31f, 0.70f, 1, 1), "Updating... %d%%", int(g_update_progress * 100));
    } else if (g_art_job.Busy() && g_art_total > 0) {
      ImGui::TextColored(ImVec4(0.31f, 0.70f, 1, 1), "Downloading player photos and team logos... %d of %d",
                         g_art_done.load(), g_art_total.load());
    } else if (!g_toast.empty() && Clock::now() - g_toast_at < std::chrono::seconds(8)) {
      ImGui::TextColored(ImVec4(0.85f, 0.80f, 0.45f, 1), "%s", g_toast.c_str());
    } else {
      ImGui::NewLine();
    }

    if (g_cfg.token.empty() && !g_cfg.offline) {
      AccountScreen();
    } else if (ImGui::BeginTabBar("tabs")) {
      // NHLLAUNCHER_TAB=<name>: open on that tab (with NHLLAUNCHER_SHOT, UI review).
      static const char* start_tab = std::getenv("NHLLAUNCHER_TAB");
      static int tab_frames = 0;
      const bool pick = start_tab && ++tab_frames < 3;
      auto tab = [pick](const char* name) {
        return ImGui::BeginTabItem(name, nullptr,
                                   pick && std::strcmp(name, start_tab) == 0 ? ImGuiTabItemFlags_SetSelected : 0);
      };
      if (tab("Play")) { PlayTab(); ImGui::EndTabItem(); }
      if (tab("Online")) { OnlineTab(); ImGui::EndTabItem(); }
      if (tab("Install")) { InstallTab(); ImGui::EndTabItem(); }
      // "Friends (1)" while a friend request waits; ### keeps the tab the same tab.
      const int waiting = IncomingRequests();
      const std::string friends_label =
          waiting ? "Friends (" + std::to_string(waiting) + ")###Friends" : std::string("Friends###Friends");
      bool friends_open = false;
      if (ImGui::BeginTabItem(friends_label.c_str(), nullptr,
                              pick && std::strcmp("Friends", start_tab) == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
        friends_open = true;
        FriendsTab();
        ImGui::EndTabItem();
      }
      if (!friends_open) PollFriends(false);
      if (tab("Stats")) { StatsTab(); ImGui::EndTabItem(); }
      if (tab("Settings")) { SettingsTab(); ImGui::EndTabItem(); }
      ImGui::EndTabBar();
    }
    ImGui::End();

    ImGui::Render();
    SDL_SetRenderDrawColor(ren, 13, 21, 32, 255);
    SDL_RenderClear(ren);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), ren);
    // NHLLAUNCHER_SHOT=<file.bmp>: save the launcher's own window after a few
    // frames (UI review without screen capture).
    static const char* shot = std::getenv("NHLLAUNCHER_SHOT");
    static int frames = 0;
    if (shot && ++frames == 30) {
      if (SDL_Surface* s = SDL_RenderReadPixels(ren, nullptr)) {
        SDL_SaveBMP(s, shot);
        SDL_DestroySurface(s);
      }
    }
    SDL_RenderPresent(ren);
  }

  ImGui_ImplSDLRenderer3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
