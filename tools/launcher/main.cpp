// RinkSide launcher (NHL Legacy online): install from your own ISO, play online
// (the game's own EA online mode against the community server, see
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
#include <wincodec.h>
#include <wrl/client.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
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
#include "renderer/core/rinkside_style.h"
#include "tools/launcher/rosterpack.h"
#include "tools/launcher/updater.h"
#include "tools/launcher/watch.h"

namespace fs = std::filesystem;
using namespace launcher;
using Clock = std::chrono::steady_clock;

namespace {

Config g_cfg;
fs::path g_exe_dir;
SDL_Window* g_win = nullptr;
SDL_Texture* g_logo_texture = nullptr;
SDL_Texture* g_rank_textures[5] = {};
ImFont* g_font_semibold = nullptr;
float g_ui_scale = 1.0f;

float UI(float value) { return value * g_ui_scale; }

SDL_Texture* LoadPngTextureResource(SDL_Renderer* renderer, int resource_id) {
  HMODULE module = GetModuleHandleW(nullptr);
  HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resource_id), MAKEINTRESOURCEW(10));
  if (!resource) return nullptr;
  const DWORD resource_size = SizeofResource(module, resource);
  HGLOBAL loaded = LoadResource(module, resource);
  const void* resource_data = loaded ? LockResource(loaded) : nullptr;
  if (!resource_data || resource_size == 0) return nullptr;

  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, resource_size);
  if (!memory) return nullptr;
  void* bytes = GlobalLock(memory);
  if (!bytes) {
    GlobalFree(memory);
    return nullptr;
  }
  std::memcpy(bytes, resource_data, resource_size);
  GlobalUnlock(memory);
  IStream* raw_stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &raw_stream))) {
    GlobalFree(memory);
    return nullptr;
  }
  Microsoft::WRL::ComPtr<IStream> stream;
  stream.Attach(raw_stream);

  Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory))))
    return nullptr;
  Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                               &decoder)))
    return nullptr;
  Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;
  Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom)))
    return nullptr;

  UINT width = 0, height = 0;
  if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0 ||
      width > 4096 || height > 4096)
    return nullptr;
  std::vector<uint8_t> pixels(size_t(width) * height * 4);
  if (FAILED(converter->CopyPixels(nullptr, width * 4, UINT(pixels.size()), pixels.data())))
    return nullptr;

  SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32,
                                           SDL_TEXTUREACCESS_STATIC, int(width), int(height));
  if (!texture) return nullptr;
  if (!SDL_UpdateTexture(texture, nullptr, pixels.data(), int(width * 4)) ||
      !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND) ||
      !SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR)) {
    SDL_DestroyTexture(texture);
    return nullptr;
  }
  return texture;
}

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

// Whether `host` (a name or an IPv4 address) is the server's host or one of its addresses.
bool IsServerHost(const std::string& host) {
  const std::string server = ServerHost();
  if (host.empty() || server.empty()) return false;
  if (_stricmp(host.c_str(), server.c_str()) == 0) return true;
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  if (getaddrinfo(server.c_str(), nullptr, &hints, &found) != 0) return false;
  bool same = false;
  for (addrinfo* a = found; a && !same; a = a->ai_next) {
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr, ip, sizeof(ip));
    same = host == ip;
  }
  freeaddrinfo(found);
  return same;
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
  // The match server, for gamertag tags and the menu's ranked-game notice (src/name_tags.h).
  std::map<std::wstring, std::wstring> env = {
      {L"NHL_PROFILE_NAME", Widen(g_cfg.username.empty() ? "Player" : g_cfg.username)},
      {L"NHL_MATCH_SERVER", Widen(g_cfg.server)}};
  // The session, for the F1 menu's Friends and Profile tabs (src/account.h).
  if (!g_cfg.token.empty()) env[L"NHL_ACCOUNT_TOKEN"] = Widen(g_cfg.token);
  return env;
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
std::string g_page = "Install";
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
  std::string stage_text;    // the builder's current "[stage] n/count text" (mu)
  std::string item;          // the file its progress line names (mu)
  std::string error;         // its last "ERROR: ..." line (mu)
  Clock::time_point started;
  std::atomic<int> stage{0}, stage_count{3};
  std::atomic<float> progress{0};  // the current stage's progress, 0..1
  std::atomic<bool> running{false};
  std::atomic<int> exit_code{-1};
  std::atomic<bool> finished{false};  // set once per run, consumed by InstallTab
} g_install;
char g_iso[512] = {}, g_install_to[512] = {};
std::string g_install_failure;  // shown under the Install button until the next run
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
std::wstring g_launch_args;
bool g_launch_online = false;

void StartGame(std::map<std::wstring, std::wstring> env, bool online, std::wstring args = {}) {
  g_launch_env = std::move(env);
  g_launch_args = args.empty() ? GameArgs() : std::move(args);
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

// Polled every frame by the Play page: launches once the roster check is done.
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
  HANDLE h = Launch(GamePath(), g_launch_args, g_launch_env, &err);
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

// Watching (watch.h): a copy of the game that loads the match by itself and only watches.
// It runs beside a game you play (its own save folder), signs in under the observer's name,
// and gets no session or game ticket: it never acts as your account.
// HYPOTHESIS: an observer copy needs neither the game tunnel nor a ticket; the Blaze server
// admits its '@' name by the minted token, and it reaches the relay directly.
void StartWatch(const WatchLink& w) {
  if (!Installed()) {
    Toast("Install the game first, then press Watch again");
    g_page = "Install";
    return;
  }
  if (g_launch_job.Busy()) return;
  auto env = GameEnv();
  env.erase(L"NHL_ACCOUNT_TOKEN");
  env[L"NHL_ONLINE"] = L"1";
  env[L"NHL_ONLINE_SERVER"] = Widen(ServerHost());
  AddWatchEnv(w, env);
  const fs::path saves = Config::Dir() / L"saves" / L"observer";
  fs::create_directories(saves);
  StartGame(std::move(env), false, L"--user_data_root \"" + saves.wstring() + L"\"");
  Toast("Starting the game to watch: it finds the match by itself");
}

// Stats.
Job g_stats_job;
json g_stats;

// --------------------------------------------------------------- screens --

void Section(const char* title) { rinkside::Section(title, g_font_semibold); }

using rinkside::EloRankColor;
using rinkside::EloRankIndex;
using rinkside::EloRankName;

std::string JsonScoreOrDash(const json& object, const char* key);

// Live games with a Watch button (GET /api/lobbies, POST /api/watch), refreshed while shown.
Job g_games_job, g_watch_job;
json g_games;
Clock::time_point g_games_at;

void WatchSection() {
  if (Clock::now() - g_games_at > std::chrono::seconds(15) && !g_games_job.Busy()) {
    g_games_at = Clock::now();
    g_games_job.Run([] { return Api("GET", "/api/lobbies"); });
  }
  if (auto r = g_games_job.Take(); r && r->ok()) g_games = r->body.value("games", json::array());
  if (auto r = g_watch_job.Take()) {
    const auto link = r->ok() ? ParseWatchLink(r->body.value("link", "")) : std::nullopt;
    if (link) StartWatch(*link);
    else Toast(r->ok() ? "The server sent an unexpected link" : r->error);
  }
  int shown = 0;
  for (const json& g : g_games) {
    // Watching is on only on a server that lists who is watching.
    if (!g.is_object() || !g.contains("watchers") || !g.value("playing", false)) continue;
    const json players = g.value("players", json::array());
    const std::string first = players.empty() || !players[0].is_object() ? "" : players[0].value("username", "");
    if (first.empty()) continue;
    if (!shown++) Section("WATCH A GAME");
    ImGui::PushID(shown);
    std::string line = g.value("mode", "Game");
    if (const json sc = g.value("score", json()); sc.is_object())
      line += "   " + sc.value("away", "") + " " + JsonScoreOrDash(sc, "away_score") + " - " +
              JsonScoreOrDash(sc, "home_score") + " " + sc.value("home", "");
    const size_t watching = g["watchers"].is_array() ? g["watchers"].size() : 0;
    if (watching) line += "   (" + std::to_string(watching) + " watching)";
    ImGui::BeginDisabled(g_watch_job.Busy() || g_launch_job.Busy());
    if (ImGui::Button("Watch", ImVec2(UI(110), UI(36)))) {
      const json body = {{"player", first}};
      g_watch_job.Run([body] { return Api("POST", "/api/watch", &body); });
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(line.c_str());
    ImGui::PopID();
  }
  if (shown) ImGui::TextDisabled("Watching opens a second copy of the game, a little behind live.");
}

int JsonIntOr(const json& object, const char* key, int fallback = 0) {
  if (!object.is_object()) return fallback;
  const auto value = object.find(key);
  if (value == object.end() || !value->is_number()) return fallback;
  return value->get<int>();
}

double JsonDoubleOr(const json& object, const char* key, double fallback = 0.0) {
  if (!object.is_object()) return fallback;
  const auto value = object.find(key);
  if (value == object.end() || !value->is_number()) return fallback;
  return value->get<double>();
}

std::string JsonStringOr(const json& object, const char* key, std::string fallback = {}) {
  if (!object.is_object()) return fallback;
  const auto value = object.find(key);
  if (value == object.end() || !value->is_string()) return fallback;
  return value->get<std::string>();
}

std::string JsonScoreOrDash(const json& object, const char* key) {
  if (!object.is_object()) return "-";
  const auto value = object.find(key);
  if (value == object.end() || !value->is_number_integer()) return "-";
  return std::to_string(value->get<int>());
}

void AccountScreen() {
  Section("ACCOUNT");
  ImGui::PushItemWidth(UI(320));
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
  if (ImGui::Button("Log in", ImVec2(UI(150), 0))) submit("/api/login");
  ImGui::SameLine();
  if (ImGui::Button("Create account", ImVec2(UI(160), 0))) submit("/api/register");
  ImGui::EndDisabled();
  if (busy) ImGui::TextDisabled("Contacting %s ...", g_cfg.server.c_str());
  ImGui::Spacing();
  ImGui::TextDisabled("Your account is also used for your Elo rating and friends list.");
  if (auto r = g_auth_job.Take()) {
    if (r->ok()) {
      g_cfg.token = r->body.value("token", "");
      g_cfg.username = r->body.value("username", g_user);
      g_cfg.offline = false;
      g_cfg.Save();
      std::memset(g_pass, 0, sizeof(g_pass));
      g_page = "Play";
      Toast("Signed in as " + g_cfg.username);
    } else {
      Toast(r->error);
    }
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
  const float label_x = UI(170), combo_w = UI(300);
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
    if (kCaps[i] == s.Int("fps_cap", -1)) cap = i;  // uncapped unless chosen (nhl_settings.h)
  label("Frame rate");
  if (ImGui::Combo("##fps", &cap, kCapNames, IM_ARRAYSIZE(kCapNames))) {
    s.Set("fps_cap", kCaps[cap]);
    changed = true;
  }
  ImGui::TextDisabled("Offline and online; Uncapped disables V-Sync.\n"
                      "Numeric caps respect V-Sync. Lockstep keeps its original pacing.");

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
  static const char* const kRenders[] = {"720p (console, fastest)",
                                         "1440p (sharper, needs a stronger GPU)"};
  label("Render resolution");
  if (ImGui::Combo("##render", &render, kRenders, IM_ARRAYSIZE(kRenders))) {
    s.Set("supersampling", render + 1);
    changed = true;
  }

  // Upscaling (ffx_effect, src/nhllegacy_app.h): how the render is scaled to the
  // window. Off unless chosen; other effects picked in the overlay show as is.
  static const char* const kEffects[] = {"bilinear", "fsr", "cas"};
  static const char* const kEffectNames[] = {"Off (plain scaling)", "AMD FSR 1 (sharper upscale)",
                                             "AMD CAS (sharpen only)"};
  const std::string effect = s.Str("ffx_effect", "bilinear");
  int effect_idx = -1;
  for (int i = 0; i < IM_ARRAYSIZE(kEffects); ++i)
    if (effect == kEffects[i]) effect_idx = i;
  label("Upscaling");
  if (ImGui::BeginCombo("##upscale", effect_idx >= 0 ? kEffectNames[effect_idx] : effect.c_str())) {
    for (int i = 0; i < IM_ARRAYSIZE(kEffects); ++i) {
      if (ImGui::Selectable(kEffectNames[i], i == effect_idx)) {
        s.Set("ffx_effect", std::string(kEffects[i]));
        changed = true;
      }
    }
    ImGui::EndCombo();
  }

  // Texture filtering (anisotropic, renderer/core/nhl_settings.h): 16x unless chosen.
  static const char* const kAniso[] = {"Off", "1x", "2x", "4x", "8x", "16x (sharpest)"};
  int aniso = s.Int("anisotropic", 5);
  if (aniso < 0 || aniso > 5) aniso = 5;
  label("Texture filtering");
  if (ImGui::Combo("##aniso", &aniso, kAniso, IM_ARRAYSIZE(kAniso))) {
    s.Set("anisotropic", aniso);
    changed = true;
  }

  // Anti-aliasing: FXAA on the swap (renderer/core/nhl_settings.h). Off unless chosen.
  static const char* const kAa[] = {"Off", "FXAA (smoother edges, softer HUD text)"};
  int aa = s.Bool("fxaa", false) ? 1 : 0;
  label("Anti-aliasing");
  if (ImGui::Combo("##aa", &aa, kAa, IM_ARRAYSIZE(kAa))) {
    s.Set("fxaa", aa == 1);
    changed = true;
  }

  if (changed) {
    if (s.Save()) Toast(Running(g_proc) ? "Saved - restart the game to apply" : "Saved");
    else Toast("Couldn't save the game's settings (is the install folder writable?)");
    loaded_at = Clock::now();
  }
  ImGui::TextDisabled("Applied when the game starts. The game speed doesn't change with the frame rate.");
}

void PlayPage() {
  Section("PLAY ONLINE");
  if (!Installed()) {
    ImGui::TextWrapped("Install your game ISO first, then come back here to launch Online Versus.");
    if (ImGui::Button("GO TO INSTALL", ImVec2(UI(190), UI(42)))) g_page = "Install";
    return;
  }

  ImGui::BeginChild("online_play_card", ImVec2(0, UI(230)), true);
  ImGui::TextColored(ImVec4(0.35f, 0.84f, 0.72f, 1), "GAME INSTALLED");
  ImGui::PushFont(nullptr, 27.0f);
  ImGui::TextUnformatted("Find your next opponent");
  ImGui::PopFont();
  ImGui::TextWrapped("Start the game here, then choose Online Versus in NHL Legacy to find or invite a player.");
  ImGui::Spacing();
  if (g_cfg.token.empty()) {
    if (ImGui::Button("SIGN IN TO PLAY ONLINE", ImVec2(UI(250), UI(44)))) {
      g_cfg.offline = false;
      g_cfg.Save();
      g_page = "Account";
    }
  } else {
    const bool running = Running(g_proc);
    ImGui::BeginDisabled(running || g_launch_job.Busy());
    if (ImGui::Button("PLAY ONLINE", ImVec2(UI(210), UI(44)))) {
      auto env = GameEnv();
      env[L"NHL_ONLINE"] = L"1";
      env[L"NHL_ONLINE_SERVER"] = Widen(ServerHost());
      env[L"NHL_ONLINE_TUNNEL"] = Widen(ServerHost()) + L":47801";
      StartGame(std::move(env), true);
    }
    ImGui::EndDisabled();
    if (g_launch_job.Busy()) ImGui::TextDisabled("Checking for roster updates...");
    ImGui::TextDisabled(running ? "The game is running." : "Server: %s", ServerHost().c_str());
  }
  ImGui::EndChild();

  WatchSection();

  Section("IN THE GAME");
  ImGui::TextWrapped("Choose Online Versus, then use Ranked Quick Match or create/browse a game. "
                     "Both players need the same game build and matching rosters.");
  if (!g_cfg.token.empty()) {
    Section("TROUBLE CONNECTING?");
    ImGui::TextWrapped("If a connection fails, report it here after closing the game.");
    ReportProblemButton();
  }
  ImGui::Spacing();
  ImGui::TextDisabled("Frame rate and resolution: Settings.");
}

// Profile and friends need an account.
bool NeedsAccount() {
  if (!g_cfg.token.empty()) return false;
  Section("YOUR RINKSIDE ACCOUNT");
  ImGui::TextWrapped("Sign in to see your profile, Elo rating, and friends.");
  if (ImGui::Button("Sign in or create an account", ImVec2(UI(300), 0))) {
    g_cfg.offline = false;
    g_cfg.Save();
    g_page = "Account";
  }
  return true;
}

void InstallTab() {
  Section("ADD YOUR GAME ISO");
  ImGui::TextWrapped(
      "Pick a raw .iso dump of your NHL Legacy disc. The installer checks it is the supported "
      "version, extracts it and sets up the PC port (about 10 GB).");
  ImGui::Spacing();
  bool selected_iso = false;
  {
    std::lock_guard<std::mutex> lock(g_dialog_mu);
    if (!g_dialog_iso.empty()) {
      std::snprintf(g_iso, sizeof(g_iso), "%s", g_dialog_iso.c_str());
      g_dialog_iso.clear();
      selected_iso = true;
    }
    if (!g_dialog_dir.empty()) {
      std::snprintf(g_install_to, sizeof(g_install_to), "%s", g_dialog_dir.c_str());
      g_dialog_dir.clear();
    }
  }
  if (selected_iso) {
    g_cfg.last_iso = g_iso;
    g_cfg.Save();
  }
  const bool running = g_install.running;
  ImGui::BeginDisabled(running);
  ImGui::TextUnformatted("Game ISO");
  ImGui::SetNextItemWidth(UI(460));
  if (ImGui::InputText("##iso", g_iso, sizeof(g_iso)) && g_cfg.last_iso != g_iso) {
    g_cfg.last_iso = g_iso;
    g_cfg.Save();
  }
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
  ImGui::TextUnformatted("Install location");
  ImGui::SetNextItemWidth(UI(460));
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
  if (ImGui::Button("Install", ImVec2(UI(160), UI(40)))) {
    g_install.running = true;
    g_install.finished = false;
    g_install_failure.clear();
    g_install.exit_code = -1;
    g_install.progress = 0;
    g_install.stage = 0;
    g_install.started = Clock::now();
    {
      std::lock_guard<std::mutex> lock(g_install.mu);
      g_install.log.clear();
      g_install.error.clear();
      g_install.stage_text = "Checking your disc image";
    }
    std::string iso = g_iso, dir = g_install_to;
    std::thread([iso, dir] {
      Subprocess proc;
      fs::path builder = g_exe_dir / L"nhl-legacy-builder.exe";
      std::wstring cmd = L"\"" + builder.wstring() + L"\" install --iso \"" + Widen(iso) +
                         L"\" --out \"" + Widen(dir) + L"\"";
      if (!proc.Start(cmd, /*merge_stderr=*/true)) {
        std::lock_guard<std::mutex> lock(g_install.mu);
        g_install.error = "Couldn't start nhl-legacy-builder.exe (it must sit next to the launcher).";
        g_install.exit_code = 1;
        g_install.running = false;
        g_install.finished = true;
        return;
      }
      char buf[512];
      std::string line;
      for (size_t n; (n = proc.Read(buf, sizeof(buf))) > 0;) {
        for (size_t i = 0; i < n; ++i) {
          char c = buf[i];
          if (c == '\r' || c == '\n') {
            // "  12.3%  ..." progress lines are redrawn with \r; keep them out of the log.
            // "[stage] n/count text" starts the next step of the install.
            float pct;
            int stage = 0, count = 0, text_at = 0;
            if (std::sscanf(line.c_str(), " %f%%", &pct) == 1) {
              g_install.progress = pct / 100.0f;
              // "  12.3%   45.6 MB/s  <current file>"
              if (const auto mbs = line.find("MB/s"); mbs != std::string::npos) {
                std::string item = line.substr(mbs + 4);
                item.erase(0, item.find_first_not_of(' '));
                item.erase(item.find_last_not_of(' ') + 1);
                std::lock_guard<std::mutex> lock(g_install.mu);
                g_install.item = item;
              }
            } else if (std::sscanf(line.c_str(), "[stage] %d/%d %n", &stage, &count, &text_at) == 2) {
              std::lock_guard<std::mutex> lock(g_install.mu);
              g_install.stage = stage;
              g_install.stage_count = count;
              g_install.stage_text = line.substr(text_at);
              g_install.item.clear();
              g_install.progress = 0;
            } else if (!line.empty()) {
              std::lock_guard<std::mutex> lock(g_install.mu);
              if (line.rfind("ERROR: ", 0) == 0) g_install.error = line.substr(7);
              g_install.log += line + "\n";
            }
            line.clear();
          } else {
            line += c;
          }
        }
      }
      g_install.exit_code = proc.Wait();
      proc.Stop();
      g_install.running = false;
      g_install.finished = true;
    }).detach();
  }
  ImGui::EndDisabled();
  ImGui::EndDisabled();
  if (running) {
    // One bar for the whole install. The builder's steps (tools/packager installer):
    // copying from the disc, installing RinkSide's files, unpacking the archives,
    // weighted by how long they usually take.
    static constexpr float kStageShare[] = {0.35f, 0.05f, 0.60f};
    std::string stage_text, item;
    {
      std::lock_guard<std::mutex> lock(g_install.mu);
      stage_text = g_install.stage_text;
      item = g_install.item;
    }
    const int stage = g_install.stage, count = g_install.stage_count;
    float overall = 0.0f;
    if (stage > 0 && count == int(std::size(kStageShare))) {
      for (int i = 0; i < stage - 1; ++i) overall += kStageShare[i];
      overall += kStageShare[stage - 1] * std::clamp(g_install.progress.load(), 0.0f, 1.0f);
    } else if (stage > 0 && count > 0) {
      overall = (float(stage - 1) + std::clamp(g_install.progress.load(), 0.0f, 1.0f)) / float(count);
    }
    const int secs = int(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() -
                                                                          g_install.started).count());
    ImGui::Spacing();
    if (stage > 0) {
      ImGui::Text("Step %d of %d: %s", stage, count, stage_text.c_str());
    } else {
      ImGui::TextUnformatted(stage_text.c_str());
    }
    char overlay[32];
    std::snprintf(overlay, sizeof(overlay), "%.0f%%", overall * 100.0f);
    ImGui::ProgressBar(overall, ImVec2(UI(460), UI(22)), overlay);
    ImGui::TextDisabled("%s%s%d:%02d elapsed - keep the launcher open until it says you're ready",
                        item.c_str(), item.empty() ? "" : "   ", secs / 60, secs % 60);
  }
  if (g_install.finished.exchange(false)) {
    fs::path game = fs::path(Widen(g_install_to)) / L"nhllegacy.exe";
    if (g_install.exit_code == 0 && fs::exists(game)) {
      g_cfg.install_dir = g_install_to;
      g_cfg.last_iso = g_iso;
      g_cfg.Save();
      g_page = "Play";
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
    } else {
      std::lock_guard<std::mutex> lock(g_install.mu);
      g_install_failure = !g_install.error.empty() ? g_install.error
                          : g_install.exit_code == 0
                              ? "the install finished but nhllegacy.exe isn't in that folder"
                              : "the installer stopped (code " +
                                    std::to_string(g_install.exit_code.load()) + ")";
    }
  }
  if (!running && !g_install_failure.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Install failed: %s",
                       g_install_failure.c_str());
    ImGui::TextDisabled("Fix that and click Install again. Details below has the installer's output.");
  }
  {
    std::lock_guard<std::mutex> lock(g_install.mu);
    if (!g_install.log.empty() && ImGui::CollapsingHeader("Details")) {
      ImGui::BeginChild("log", ImVec2(0, UI(180)), ImGuiChildFlags_Borders);
      ImGui::TextUnformatted(g_install.log.c_str());
      ImGui::SetScrollHereY(1.0f);
      ImGui::EndChild();
    }
  }
  Section("CURRENT INSTALL");
  ImGui::TextUnformatted(Installed() ? g_cfg.install_dir.c_str() : "not installed");
  ImGui::Spacing();
  ImGui::TextWrapped("Moved or reinstalled the game yourself? Put that folder (the one with "
                     "nhllegacy.exe) in the install location box above and click:");
  if (ImGui::Button("Use that folder")) {
    if (fs::exists(fs::path(Widen(g_install_to)) / L"nhllegacy.exe")) {
      g_cfg.install_dir = g_install_to;
      g_cfg.Save();
      g_page = "Play";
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
  if (ImGui::Button("Get the latest rosters", ImVec2(UI(220), 0))) {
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

void ProfileTab() {
  if (NeedsAccount()) return;
  static bool loaded = false;
  static std::string loaded_user;
  if (loaded_user != g_cfg.username) {
    loaded_user = g_cfg.username;
    loaded = false;
    g_stats = json{};
  }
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
    const int elo = JsonIntOr(g_stats, "rating", 1000);
    const std::string rank = JsonStringOr(g_stats, "rank", EloRankName(elo));
    // Placement games first (the match server's PLACEMENT_GAMES): no rank badge yet.
    const bool placed = rank != "Unranked";
    std::string placement;
    if (!placed && g_stats.contains("placement") && g_stats["placement"].is_object())
      placement = std::to_string(JsonIntOr(g_stats["placement"], "played")) + "/" +
                  std::to_string(JsonIntOr(g_stats["placement"], "required", 5));
    const std::string username = JsonStringOr(g_stats, "username", g_cfg.username);
    const std::string joined = JsonStringOr(g_stats, "joined");
    Section("PLAYER PROFILE");
    ImGui::BeginChild("profile_summary", ImVec2(0, UI(188)), true);
    ImGui::BeginGroup();
    if (SDL_Texture* rank_texture = placed ? g_rank_textures[EloRankIndex(elo)] : nullptr) {
      ImGui::Image((ImTextureID)(intptr_t)rank_texture, ImVec2(UI(144), UI(144)));
      ImGui::SameLine(0, UI(20));
    }
    ImGui::BeginGroup();
    ImGui::TextDisabled("PLAYER");
    ImGui::PushFont(nullptr, 29.0f);
    ImGui::TextUnformatted(username.c_str());
    ImGui::PopFont();
    if (!joined.empty()) ImGui::TextDisabled("Member since %s", joined.c_str());
    ImGui::EndGroup();
    ImGui::EndGroup();
    ImGui::SameLine(ImGui::GetWindowWidth() - UI(300));
    ImGui::BeginGroup();
    ImGui::TextDisabled("ELO RATING");
    ImGui::PushFont(nullptr, 38.0f);
    ImGui::Text("%d", elo);
    ImGui::PopFont();
    if (placed)
      ImGui::TextColored(EloRankColor(elo), "%s", rank.c_str());
    else
      ImGui::TextDisabled("Placement %s", placement.empty() ? "in progress" : placement.c_str());
    ImGui::EndGroup();
    ImGui::SameLine(ImGui::GetWindowWidth() - UI(185));
    ImGui::BeginGroup();
    ImGui::TextDisabled("RECORD");
    ImGui::Text("%d-%d-%d", JsonIntOr(g_stats, "wins"), JsonIntOr(g_stats, "losses"),
                JsonIntOr(g_stats, "draws"));
    ImGui::EndGroup();
    ImGui::EndChild();
    Section("RANK PROGRESSION");
    static const char* rank_names[] = {"Rookie", "Prospect", "Starter", "All-Star", "Hall of Fame"};
    static const char* rank_ranges[] = {"Below 900", "900–1099", "1100–1299", "1300–1499", "1500+"};
    static const int rank_minimums[] = {0, 900, 1100, 1300, 1500};
    const int current_rank = EloRankIndex(elo);
    const float rank_gap = UI(8.0f);
    const float rank_card_width = (ImGui::GetContentRegionAvail().x - rank_gap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
      if (i > 0) ImGui::SameLine(0, rank_gap);
      const bool current = i == current_rank;
      const ImVec4 accent = EloRankColor(rank_minimums[i]);
      ImGui::PushID(i);
      ImGui::PushStyleColor(ImGuiCol_ChildBg,
                            current ? ImVec4(0.085f, 0.16f, 0.21f, 1.0f)
                                    : ImVec4(0.052f, 0.077f, 0.11f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_Border,
                            current ? accent : ImVec4(0.13f, 0.19f, 0.26f, 1.0f));
      ImGui::BeginChild("rank_card", ImVec2(rank_card_width, UI(194)), true,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
      const float inner_width = ImGui::GetContentRegionAvail().x;
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (inner_width - UI(104.0f)) * 0.5f);
      if (SDL_Texture* texture = g_rank_textures[i])
        ImGui::Image((ImTextureID)(intptr_t)texture, ImVec2(UI(104), UI(104)));
      else
        ImGui::Dummy(ImVec2(UI(104), UI(104)));
      const float name_width = ImGui::CalcTextSize(rank_names[i]).x;
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (inner_width - name_width) * 0.5f);
      if (current && g_font_semibold) ImGui::PushFont(g_font_semibold);
      ImGui::TextColored(current ? accent : ImVec4(0.82f, 0.87f, 0.92f, 1.0f), "%s", rank_names[i]);
      if (current && g_font_semibold) ImGui::PopFont();
      const float range_width = ImGui::CalcTextSize(rank_ranges[i]).x;
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (inner_width - range_width) * 0.5f);
      ImGui::TextDisabled("%s", rank_ranges[i]);
      ImGui::EndChild();
      ImGui::PopStyleColor(2);
      ImGui::PopID();
    }

    Section("CAREER");
    static const char* stat_names[] = {"Games", "Wins", "Losses", "Goals for", "Goals against"};
    const int stat_values[] = {JsonIntOr(g_stats, "games"), JsonIntOr(g_stats, "wins"),
                               JsonIntOr(g_stats, "losses"), JsonIntOr(g_stats, "goals_for"),
                               JsonIntOr(g_stats, "goals_against")};
    const float stat_gap = UI(8.0f);
    const float stat_card_width = (ImGui::GetContentRegionAvail().x - stat_gap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
      if (i > 0) ImGui::SameLine(0, stat_gap);
      ImGui::PushID(i + 10);
      ImGui::BeginChild("career_stat", ImVec2(stat_card_width, UI(80)), true,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::PushFont(nullptr, 27.0f);
      ImGui::Text("%d", stat_values[i]);
      ImGui::PopFont();
      ImGui::TextDisabled("%s", stat_names[i]);
      ImGui::EndChild();
      ImGui::PopID();
    }
    Section("RECENT GAMES");
    const auto recent = g_stats.find("recent");
    if (recent != g_stats.end() && recent->is_array() && !recent->empty() &&
        ImGui::BeginTable("recent_games", 4,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                              ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) {
      ImGui::TableSetupColumn("MATCH", ImGuiTableColumnFlags_WidthStretch, 2.5f);
      ImGui::TableSetupColumn("SCORE", ImGuiTableColumnFlags_WidthFixed, UI(96.0f));
      ImGui::TableSetupColumn("RESULT", ImGuiTableColumnFlags_WidthFixed, UI(100.0f));
      ImGui::TableSetupColumn("ELO", ImGuiTableColumnFlags_WidthFixed, UI(120.0f));
      ImGui::TableHeadersRow();
      for (const auto& match : *recent) {
        if (!match.is_object()) continue;
        const bool host = JsonStringOr(match, "host") == g_cfg.username;
        const std::string opponent = JsonStringOr(match, host ? "guest" : "host");
        const int opponent_elo = JsonIntOr(match, host ? "guest_rating" : "host_rating", 1000);
        const std::string mine = JsonScoreOrDash(match, host ? "host_score" : "guest_score");
        const std::string theirs = JsonScoreOrDash(match, host ? "guest_score" : "host_score");
        const std::string status = JsonStringOr(match, "status");
        const std::string mode = JsonStringOr(match, "mode");
        const char* elo_change_key = host ? "host_elo_change" : "guest_elo_change";
        const char* elo_after_key = host ? "host_elo_after" : "guest_elo_after";
        const double elo_change = JsonDoubleOr(match, elo_change_key);
        const double elo_after = JsonDoubleOr(match, elo_after_key);
        const int my_score = JsonIntOr(match, host ? "host_score" : "guest_score", -1);
        const int their_score = JsonIntOr(match, host ? "guest_score" : "host_score", -1);
        const bool complete = status == "confirmed" && my_score >= 0 && their_score >= 0;
        const char* result = !complete ? "—" : my_score > their_score ? "WIN" :
                             my_score < their_score ? "LOSS" : "DRAW";
        const ImVec4 result_color = !complete ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) :
                                    my_score > their_score ? ImVec4(0.25f, 0.86f, 0.60f, 1.0f) :
                                    my_score < their_score ? ImVec4(0.95f, 0.42f, 0.42f, 1.0f) :
                                                             ImVec4(0.82f, 0.77f, 0.45f, 1.0f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("vs %s", opponent.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%d ELO", opponent_elo);
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%s  –  %s", mine.c_str(), theirs.c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextColored(result_color, "%s", result);
        ImGui::TableSetColumnIndex(3);
        if (mode != "ranked_versus") {
          ImGui::TextDisabled("Unranked");
        } else if (status != "confirmed") {
          ImGui::TextDisabled("Pending");
        } else if (match.find(elo_change_key) == match.end() ||
                   !match[elo_change_key].is_number() || match.find(elo_after_key) == match.end() ||
                   !match[elo_after_key].is_number()) {
          ImGui::TextDisabled("—");
        } else {
          const ImVec4 change_color = elo_change > 0.0 ? ImVec4(0.25f, 0.86f, 0.60f, 1.0f) :
                                      elo_change < 0.0 ? ImVec4(0.95f, 0.42f, 0.42f, 1.0f) :
                                                         ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
          ImGui::TextColored(change_color, "%.0f  %+.0f", elo_after, elo_change);
        }
      }
      ImGui::EndTable();
    } else {
      ImGui::TextDisabled("No recent matches yet.");
    }
  } else if (g_stats_job.Busy()) {
    ImGui::TextDisabled("Loading your profile...");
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
  static std::string loaded_user;
  if (loaded_user != g_cfg.username) {
    loaded_user = g_cfg.username;
    g_friends = json{};
    g_friends_at = {};
  }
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

  Section("YOUR FRIENDS");
  const bool friends_loading = g_friends.is_null() && g_friends_job.Busy();
  if (friends_loading)
    ImGui::TextDisabled("Loading your friends...");
  else if (g_friends.is_null())
    ImGui::TextDisabled("Couldn't load friends. Check your connection and refresh.");
  const json friends = g_friends.is_object() ? g_friends.value("friends", json::array()) : json::array();
  const int online_count = int(std::count_if(friends.begin(), friends.end(), [](const json& f) {
    return f.value("online", false);
  }));
  if (g_friends.is_object()) {
    ImGui::Text("%d friends", int(friends.size()));
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.35f, 0.84f, 0.72f, 1), "%d in game", online_count);
  }
  const json incoming = g_friends.is_object() ? g_friends.value("incoming", json::array()) : json::array();
  Section("INCOMING REQUESTS");
  if (incoming.empty()) {
    ImGui::TextDisabled(g_friends.is_object() ? "No incoming requests." :
                        friends_loading ? "Loading requests..." : "Requests aren't available until the server responds.");
  }
  for (const auto& n : incoming) {
    const std::string who = n.get<std::string>();
    ImGui::PushID(who.c_str());
    ImGui::TextUnformatted(who.c_str());
    ImGui::SameLine(UI(260));
    ImGui::BeginDisabled(g_friend_action_job.Busy());
    if (ImGui::SmallButton("Accept")) FriendAction("POST", who);
    ImGui::SameLine();
    if (ImGui::SmallButton("Decline")) FriendAction("DELETE", who);
    ImGui::EndDisabled();
    ImGui::PopID();
  }

  Section("FRIENDS");
  if (friends.empty())
    ImGui::TextDisabled(g_friends.is_object() ? "No friends yet. Add one below with their username." :
                        friends_loading ? "Loading friends..." : "Your friends aren't available right now.");
  for (const auto& f : friends) {
    const std::string who = f.value("username", "");
    ImGui::PushID(who.c_str());
    ImGui::Text("%-16s", who.c_str());
    ImGui::SameLine(UI(200));
    if (f.value("online", false)) ImGui::TextColored(ImVec4(0.40f, 0.85f, 0.40f, 1), "in the game");
    else ImGui::TextDisabled("offline");
    ImGui::SameLine(UI(340));
    if (ImGui::SmallButton("Remove")) FriendAction("DELETE", who);
    ImGui::PopID();
  }

  const json outgoing = g_friends.is_object() ? g_friends.value("outgoing", json::array()) : json::array();
  Section("SENT REQUESTS");
  if (outgoing.empty()) {
    ImGui::TextDisabled(g_friends.is_object() ? "No pending sent requests." :
                        friends_loading ? "Loading requests..." : "Requests aren't available until the server responds.");
  }
  for (const auto& n : outgoing) {
    const std::string who = n.get<std::string>();
    ImGui::PushID(who.c_str());
    ImGui::TextUnformatted(who.c_str());
    ImGui::SameLine(UI(260));
    ImGui::TextDisabled("Waiting for them to accept");
    ImGui::SameLine();
    ImGui::BeginDisabled(g_friend_action_job.Busy());
    if (ImGui::SmallButton("Cancel")) FriendAction("DELETE", who);
    ImGui::EndDisabled();
    ImGui::PopID();
  }

  Section("ADD A FRIEND");
  static char name[32] = {};
  ImGui::BeginDisabled(g_friend_action_job.Busy());
  ImGui::SetNextItemWidth(UI(260));
  const bool enter = ImGui::InputTextWithHint("##friend", "Their RinkSide username", name, sizeof(name),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  if ((ImGui::Button("Send request") || enter) && name[0]) {
    FriendAction("POST", name);
    name[0] = 0;
  }
  ImGui::EndDisabled();

  Section("PLAYING A FRIEND");
  ImGui::TextWrapped(
      "Both of you: Play online, then Online Versus. The host picks Play a Friend and, on the "
      "team screen, presses the right stick to invite. The friend gets a box in their game: "
      "press A to join.");
  ImGui::Spacing();
  if (ImGui::Button("Refresh")) g_friends_at = {};
}

void SettingsTab() {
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
    ImGui::TextUnformatted("Not signed in.");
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

void ApplyStyle() { rinkside::ApplyStyle(ImGui::GetStyle()); }

bool NavButton(const char* label, const char* page = nullptr) {
  if (!page) page = label;
  const bool selected = g_page == page;
  if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.08f, 0.38f, 0.48f, 1));
  else ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.065f, 0.095f, 0.14f, 0));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.10f, 0.27f, 0.34f, 1));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.08f, 0.38f, 0.48f, 1));
  ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.08f, 0.5f));
  const bool clicked = ImGui::Button(label, ImVec2(-1, UI(38)));
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(3);
  if (clicked) g_page = page;
  return clicked;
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
  g_page = Installed() ? "Play" : "Install";
  std::snprintf(g_iso, sizeof(g_iso), "%s", g_cfg.last_iso.c_str());
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  // rinkside://watch links (the website's Watch button) open this launcher.
  RegisterScheme(SelfPath().wstring());
  if (argc >= 2 && std::strncmp(argv[1], "rinkside:", 9) == 0) {
    const auto link = ParseWatchLink(argv[1]);
    const std::string host = link ? link->stream.substr(0, link->stream.rfind(':')) : "";
    // A link from any page could name any host: ask before watching one that isn't this
    // launcher's server.
    const std::string ask = "This link watches a game streamed from " + host + ", not from your RinkSide server (" +
                            ServerHost() + ").\n\nWatch it?";
    const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Watch"},
                                                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"}};
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_WARNING, nullptr, "Watch a game", ask.c_str(), 2, buttons, nullptr};
    int answer = 1;
    if (!link) {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Watch a game", "That watch link isn't valid.", nullptr);
    } else if (IsServerHost(host) || (SDL_ShowMessageBox(&box, &answer) && answer == 1)) {
      StartWatch(*link);
      if (g_page != "Install") g_page = "Play";
    }
  }
  // The launcher a self-update replaced; it may still be closing for a moment.
  std::thread([] {
    for (int i = 0; i < 10; ++i, Sleep(1000)) CleanOldFiles(g_exe_dir);
  }).detach();
  if (g_cfg.auto_update) StartUpdate();
  StartArtSync();

  if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
  SDL_Window* win = SDL_CreateWindow("RinkSide", 1040, 680, SDL_WINDOW_RESIZABLE);
  SDL_SetWindowMinimumSize(win, 900, 620);
  g_win = win;
  SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
  SDL_SetRenderVSync(ren, 1);
  const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  g_logo_texture = LoadPngTextureResource(ren, 101);
  for (int i = 0; i < 5; ++i) g_rank_textures[i] = LoadPngTextureResource(ren, 102 + i);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  const char* font = "C:\\Windows\\Fonts\\segoeui.ttf";
  if (fs::exists(font)) io.FontDefault = io.Fonts->AddFontFromFileTTF(font, 20.0f);
  const char* semibold_font = "C:\\Windows\\Fonts\\seguisb.ttf";
  if (fs::exists(semibold_font))
    g_font_semibold = io.Fonts->AddFontFromFileTTF(semibold_font, 20.0f);
  ApplyStyle();
  const ImGuiStyle base_style = ImGui::GetStyle();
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

    const ImVec2 display_size = ImGui::GetIO().DisplaySize;
    g_ui_scale = std::clamp(std::min(display_size.x / 1040.0f, display_size.y / 680.0f),
                            0.82f, 1.65f);
    ImGuiStyle& frame_style = ImGui::GetStyle();
    frame_style = base_style;
    frame_style.ScaleAllSizes(g_ui_scale);
    frame_style.FontScaleMain = base_style.FontScaleMain * g_ui_scale;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (g_logo_texture) {
      ImGui::Image((ImTextureID)(intptr_t)g_logo_texture, ImVec2(UI(190), UI(40)));
    } else {
      ImGui::PushFont(nullptr, 27.0f);
      ImGui::TextColored(ImVec4(0.31f, 0.82f, 0.86f, 1), "RINK");
      ImGui::SameLine(0, UI(2));
      ImGui::TextUnformatted("SIDE");
      ImGui::PopFont();
    }
    if (!g_cfg.token.empty()) {
      ImGui::SameLine(ImGui::GetWindowWidth() - UI(224));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UI(12), UI(8)));
      ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.065f, 0.095f, 0.14f, 1.0f));
      ImGui::BeginChild("account_chip", ImVec2(UI(204), UI(42)), true,
                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::TextColored(ImVec4(0.40f, 0.84f, 0.68f, 1.0f), "●");
      ImGui::SameLine(0, UI(8));
      if (g_font_semibold) ImGui::PushFont(g_font_semibold);
      ImGui::TextUnformatted(g_cfg.username.c_str());
      if (g_font_semibold) ImGui::PopFont();
      ImGui::EndChild();
      ImGui::PopStyleColor();
      ImGui::PopStyleVar();
    }
    if (FinishUpdate()) quit = true;
    FinishArtSync();
    FinishGameStart();  // any page: a Watch link can start the game while signed out
    if (g_update_job.Busy()) {
      ImGui::TextColored(ImVec4(0.31f, 0.82f, 0.86f, 1), "Updating... %d%%", int(g_update_progress * 100));
    } else if (g_art_job.Busy() && g_art_total > 0) {
      ImGui::TextColored(ImVec4(0.31f, 0.70f, 1, 1), "Downloading player photos and team logos... %d of %d",
                         g_art_done.load(), g_art_total.load());
    } else if (!g_toast.empty() && Clock::now() - g_toast_at < std::chrono::seconds(8)) {
      ImGui::TextColored(ImVec4(0.85f, 0.80f, 0.45f, 1), "%s", g_toast.c_str());
    }
    ImGui::Separator();

    // Keep the developer screenshot hook useful while switching to persistent navigation.
    static const char* start_tab = std::getenv("NHLLAUNCHER_TAB");
    static int tab_frames = 0;
    if (start_tab && tab_frames++ < 3) {
      std::string requested = start_tab;
      if (requested == "Home" || requested == "Online") requested = "Play";
      if (requested == "Stats") requested = "Profile";
      g_page = requested;
    }

    ImGui::BeginChild("navigation", ImVec2(UI(170), 0), true);
    ImGui::TextDisabled("RINKSIDE");
    ImGui::Spacing();
    NavButton("Install");
    NavButton("Play");
    NavButton("Profile");
    const int waiting = IncomingRequests();
    const std::string friends_label = waiting ? "Friends (" + std::to_string(waiting) + ")" : "Friends";
    NavButton(friends_label.c_str(), "Friends");
    ImGui::Spacing();
    ImGui::Separator();
    NavButton("Settings");
    if (g_cfg.token.empty()) NavButton("Account");
    ImGui::EndChild();

    if (g_page != "Friends") PollFriends(false);

    ImGui::SameLine();
    ImGui::BeginChild("page", ImVec2(0, 0), true);
    if (g_page == "Install") InstallTab();
    else if (g_page == "Play") PlayPage();
    else if (g_page == "Friends") FriendsTab();
    else if (g_page == "Profile") ProfileTab();
    else if (g_page == "Stats") ProfileTab();
    else if (g_page == "Settings") SettingsTab();
    else if (g_page == "Account") AccountScreen();
    else {
      g_page = Installed() ? "Play" : "Install";
      if (g_page == "Play") PlayPage();
      else InstallTab();
    }
    ImGui::EndChild();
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
  if (g_logo_texture) SDL_DestroyTexture(g_logo_texture);
  for (SDL_Texture*& texture : g_rank_textures) {
    if (texture) SDL_DestroyTexture(texture);
  }
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  if (SUCCEEDED(com_result)) CoUninitialize();
  return 0;
}
