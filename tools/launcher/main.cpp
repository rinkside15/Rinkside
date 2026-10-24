// NHL Legacy Online launcher: account, install from your own ISO, play offline,
// find online matches (host streaming through the match server's relay), LAN
// host/join, result reporting, stats.
//
// Layout it expects (release zip): launcher beside nhl-legacy-builder.exe and
// nhlstream.exe (+ SDL3.dll, ffmpeg.exe); the game itself lives in the install
// folder the user picks.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <shellapi.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>\n#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include "src/stream/subprocess.h"
#include "tools/launcher/config.h"
#include "tools/launcher/http.h"

#pragma comment(lib, "iphlpapi.lib")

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

fs::path ClientPath() {
  fs::path p = g_exe_dir / L"nhlstream.exe";
  return fs::exists(p) ? p : fs::path(Widen(g_cfg.install_dir)) / L"nhlstream.exe";
}

// Per-account save folder, so every account on this PC keeps its own progress.
fs::path SaveDir() {
  fs::path p = Config::Dir() / L"saves" / Widen(g_cfg.username.empty() ? "local" : g_cfg.username);
  fs::create_directories(p);
  return p;
}

std::string RelayAddress(uint16_t port) {
  URL_COMPONENTS uc{sizeof(uc)};
  wchar_t host[256] = {};
  uc.lpszHostName = host;
  uc.dwHostNameLength = 255;
  std::wstring url = Widen(g_cfg.server);
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return {};
  return Narrow(host) + ":" + std::to_string(port);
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

std::vector<std::string> LocalIPv4s() {
  std::vector<std::string> out;
  ULONG size = 16 * 1024;
  std::vector<uint8_t> buf(size);
  auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr, addrs,
                           &size) != NO_ERROR) {
    return out;
  }
  for (auto* a = addrs; a; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
      char ip[64];
      auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
      inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
      out.push_back(ip);
    }
  }
  return out;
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
enum class Online { kIdle, kQueued, kPlaying, kReport, kAwaitConfirm, kConfirm };
Online g_online = Online::kIdle;
int g_mode = 0;  // 0 = versus, 1 = ranked
const char* kModes[] = {"versus", "ranked_versus"};
const char* kModeNames[] = {"Versus", "Ranked"};
std::string g_ticket;
json g_match;  // match info from the server
HANDLE g_proc = nullptr;
Job g_queue_job, g_poll_job, g_report_job;
Clock::time_point g_next_poll;
int g_my_score = 0, g_their_score = 0;
json g_reported;  // match record while confirming

// LAN.
char g_lan_ip[64] = {};
HANDLE g_lan_proc = nullptr;

// Stats.
Job g_stats_job;
json g_stats;

// Live NHL schedule shown on the Play tab. Keep the request off the UI thread.
void Section(const char* title);

struct NhlGame {
  std::string date;
  std::string sort_key;
  std::string time;
  std::string away;
  std::string home;
};

Job g_nhl_schedule_job;
std::vector<NhlGame> g_nhl_games;
bool g_nhl_schedule_loaded = false;
std::string g_nhl_schedule_error;
Clock::time_point g_nhl_schedule_last_fetch;

std::string EasternTime(const std::string& utc, const std::string& offset) {
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  if (std::sscanf(utc.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day,
                  &hour, &minute, &second) != 6) return {};
  const int offset_start = (!offset.empty() && (offset[0] == '-' || offset[0] == '+')) ? 1 : 0;
  int offset_hour = 0, offset_minute = 0;
  if (std::sscanf(offset.c_str() + offset_start, "%d:%d", &offset_hour, &offset_minute) != 2) return {};
  const int sign = !offset.empty() && offset[0] == '-' ? -1 : 1;
  int minutes = hour * 60 + minute + sign * (offset_hour * 60 + offset_minute);
  while (minutes < 0) minutes += 24 * 60;
  while (minutes >= 24 * 60) minutes -= 24 * 60;
  int hour12 = (minutes / 60) % 12;
  if (hour12 == 0) hour12 = 12;
  const char* suffix = minutes / 60 >= 12 ? "PM" : "AM";
  char text[32];
  std::snprintf(text, sizeof(text), "%d:%02d %s ET", hour12, minutes % 60, suffix);
  return text;
}

void StartNhlScheduleFetch() {
  g_nhl_schedule_job.Run([] {
    return Request("GET", "https://api-web.nhle.com", "/v1/schedule/now");
  });
  g_nhl_schedule_last_fetch = Clock::now();
}

void UpdateNhlSchedule() {
  if (!g_nhl_schedule_loaded ||
      Clock::now() - g_nhl_schedule_last_fetch > std::chrono::hours(6)) {
    if (!g_nhl_schedule_job.Busy()) StartNhlScheduleFetch();
  }
  auto result = g_nhl_schedule_job.Take();
  if (!result) return;
  g_nhl_schedule_loaded = true;
  g_nhl_schedule_error.clear();
  g_nhl_games.clear();
  if (!result->ok() || !result->body.is_object()) {
    g_nhl_schedule_error = result->error.empty() ? "Schedule response was invalid" : result->error;
    return;
  }

  const auto weeks = result->body.value("gameWeek", json::array());
  for (const auto& week : weeks) {
    if (!week.is_object()) continue;
    const std::string week_date = week.value("date", "");
    const auto games = week.value("games", json::array());
    for (const auto& game : games) {
      if (!game.is_object() || game.value("gameType", 0) != 2 ||
          game.value("gameState", "") != "FUT") continue;
      const std::string utc = game.value("startTimeUTC", "");
      const std::string offset = game.value("easternUTCOffset", "");
      const auto away = game.value("awayTeam", json::object());
      const auto home = game.value("homeTeam", json::object());
      const std::string away_abbrev = away.value("abbrev", "");
      const std::string home_abbrev = home.value("abbrev", "");
      const std::string time = EasternTime(utc, offset);
      if (away_abbrev.empty() || home_abbrev.empty() || time.empty()) continue;
      g_nhl_games.push_back({week_date, utc, time, away_abbrev, home_abbrev});
    }
  }
  std::sort(g_nhl_games.begin(), g_nhl_games.end(),
            [](const NhlGame& a, const NhlGame& b) { return a.sort_key < b.sort_key; });
}

void UpcomingNhlGames() {
  UpdateNhlSchedule();
  Section("UPCOMING NHL GAMES");
  if (!g_nhl_schedule_error.empty()) {
    ImGui::TextDisabled("NHL schedule unavailable: %s", g_nhl_schedule_error.c_str());
    if (ImGui::SmallButton("Retry NHL schedule")) {
      g_nhl_schedule_loaded = false;
      StartNhlScheduleFetch();
    }
    return;
  }
  if (!g_nhl_schedule_loaded) {
    ImGui::TextDisabled("Loading this season's NHL schedule...");
    return;
  }
  if (g_nhl_games.empty()) {
    ImGui::TextDisabled("No upcoming regular-season games are listed right now.");
    return;
  }
  int shown = 0;
  for (const auto& game : g_nhl_games) {
    ImGui::BulletText("%s  %s @ %s   %s", game.date.c_str(), game.away.c_str(),
                      game.home.c_str(), game.time.c_str());
    if (++shown == 6) break;
  }
  ImGui::TextDisabled("Live NHL schedule • regular season • Eastern Time");
}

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

void PlayTab() {
  Section("PLAY");
  UpcomingNhlGames();
  if (!Installed()) {
    ImGui::TextWrapped("The game isn't installed yet. Go to Install and pick your NHL Legacy ISO.");
    return;
  }
  const bool running = Running(g_lan_proc) || Running(g_proc);
  ImGui::BeginDisabled(running);
  if (ImGui::Button("Play offline", ImVec2(220, 44))) {
    std::string err;
    HANDLE h = Launch(GamePath(), GameArgs(), GameEnv(), &err);
    if (h) {
      CloseHandle(h);
      Toast("Game started");
    } else {
      Toast(err);
    }
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::TextDisabled("Saves are kept per account.");

  Section("PLAY WITH A FRIEND ON YOUR NETWORK (LAN)");
  ImGui::TextWrapped("The host runs the game; the friend sees it streamed and plays as player 2.");
  ImGui::BeginDisabled(running);
  if (ImGui::Button("Host LAN game", ImVec2(220, 0))) {
    auto env = GameEnv();
    env[L"NHL_STREAM"] = L"host";
    env[L"NHL_STREAM_KBPS"] = std::to_wstring(g_cfg.stream_kbps);
    std::string err;
    g_lan_proc = Launch(GamePath(), GameArgs(), env, &err);
    Toast(g_lan_proc ? "Hosting - your friend joins with one of the addresses below" : err);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  std::string ips;
  for (const auto& ip : LocalIPv4s()) ips += (ips.empty() ? "" : ", ") + ip;
  ImGui::TextDisabled("Your address: %s", ips.empty() ? "unknown" : ips.c_str());
  ImGui::SetNextItemWidth(220);
  ImGui::InputTextWithHint("##lanip", "Host's address", g_lan_ip, sizeof(g_lan_ip));
  ImGui::SameLine();
  ImGui::BeginDisabled(!g_lan_ip[0]);
  if (ImGui::Button("Join LAN game")) {
    std::string err;
    std::wstring args = L"--host " + Widen(g_lan_ip) + L" --name \"" +
                        Widen(g_cfg.username.empty() ? "guest" : g_cfg.username) + L"\"";
    HANDLE h = Launch(ClientPath(), args, {}, &err);
    if (h) CloseHandle(h);
    Toast(h ? "Joining..." : err);
  }
  ImGui::EndDisabled();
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

void StartQueue() {
  json body = {{"mode", kModes[g_mode]}, {"can_host", Installed()}};
  g_queue_job.Run([body] { return Api("POST", "/api/queue", &body); });
}

void LaunchMatch() {
  const std::string relay = RelayAddress(uint16_t(g_match.value("relay_port", 47800)));
  std::string err;
  if (g_match.value("role", "") == "host") {
    auto env = GameEnv();
    env[L"NHL_STREAM"] = L"host";
    env[L"NHL_STREAM_RELAY"] = Widen(relay);
    env[L"NHL_STREAM_MATCH"] = Widen(g_match.value("match_id", ""));
    env[L"NHL_STREAM_KEY"] = Widen(g_match.value("key", ""));
    env[L"NHL_STREAM_KBPS"] = std::to_wstring(g_cfg.stream_kbps);
    g_proc = Launch(GamePath(), GameArgs(), env, &err);
  } else {
    std::wstring args = L"--relay " + Widen(relay) + L" --match " +
                        Widen(g_match.value("match_id", "")) + L" --key " +
                        Widen(g_match.value("key", "")) + L" --name \"" + Widen(g_cfg.username) + L"\"";
    g_proc = Launch(ClientPath(), args, {}, &err);
  }
  if (!g_proc) {
    Toast(err);
    g_online = Online::kIdle;
    return;
  }
  g_online = Online::kPlaying;
}

void OnlineTab() {
  if (NeedsAccount()) return;
  const bool host = g_match.value("role", "") == "host";
  const std::string match_id = g_match.value("match_id", "");
  const std::string opponent = g_match.value("opponent", "");

  switch (g_online) {
    case Online::kIdle: {
      Section("FIND A MATCH");
      ImGui::SetNextItemWidth(200);
      ImGui::Combo("Mode", &g_mode, kModeNames, 2);
      ImGui::TextDisabled(Installed() ? "You can host (game installed) or join as a guest."
                                      : "Without the game installed you join as a guest.");
      ImGui::Spacing();
      ImGui::BeginDisabled(g_queue_job.Busy());
      if (ImGui::Button("Find match", ImVec2(220, 44))) StartQueue();
      ImGui::EndDisabled();
      if (auto r = g_queue_job.Take()) {
        if (r->ok()) {
          g_ticket = r->body.value("ticket", "");
          g_online = Online::kQueued;
          g_next_poll = Clock::now();
        } else {
          Toast(r->error);
        }
      }
      break;
    }
    case Online::kQueued: {
      Section("SEARCHING");
      ImGui::Text("Looking for an opponent in %s %c", kModeNames[g_mode],
                  "|/-\\"[int(ImGui::GetTime() * 6) % 4]);
      if (Clock::now() >= g_next_poll && !g_poll_job.Busy()) {
        std::string path = "/api/queue/" + g_ticket;
        g_poll_job.Run([path] { return Api("GET", path); });
        g_next_poll = Clock::now() + std::chrono::seconds(1);
      }
      if (auto r = g_poll_job.Take()) {
        if (!r->ok()) {
          Toast(r->error);
          g_online = Online::kIdle;
        } else if (r->body.value("status", "") == "matched") {
          g_match = r->body["match"];
          Toast("Matched vs " + g_match.value("opponent", "?"));
          LaunchMatch();
        } else if (r->body.contains("position")) {
          ImGui::TextDisabled("Position in queue: %d", r->body["position"].get<int>());
        }
      }
      if (ImGui::Button("Cancel")) {
        std::string path = "/api/queue/" + g_ticket;
        std::thread([path] { Api("DELETE", path); }).detach();
        g_online = Online::kIdle;
      }
      break;
    }
    case Online::kPlaying: {
      Section("IN A MATCH");
      ImGui::Text("Playing vs %s (%s) - you are the %s.", opponent.c_str(),
                  g_match.value("mode", "") == "ranked_versus" ? "ranked" : "versus",
                  host ? "host" : "guest");
      ImGui::TextDisabled(host ? "Close the game when the match is over to report the result."
                               : "Close the stream window when the match is over.");
      if (!Running(g_proc)) {
        CloseHandle(g_proc);
        g_proc = nullptr;
        g_my_score = g_their_score = 0;
        g_online = host ? Online::kReport : Online::kAwaitConfirm;
        g_next_poll = Clock::now();
      }
      break;
    }
    case Online::kReport: {
      Section("REPORT THE RESULT");
      ImGui::Text("Final score vs %s:", opponent.c_str());
      ImGui::SetNextItemWidth(120);
      ImGui::InputInt(("You (" + g_cfg.username + ")").c_str(), &g_my_score);
      ImGui::SetNextItemWidth(120);
      ImGui::InputInt(opponent.c_str(), &g_their_score);
      g_my_score = std::clamp(g_my_score, 0, 99);
      g_their_score = std::clamp(g_their_score, 0, 99);
      ImGui::BeginDisabled(g_report_job.Busy());
      if (ImGui::Button("Submit result", ImVec2(200, 0))) {
        json body = {{"host_score", g_my_score}, {"guest_score", g_their_score}};
        std::string path = "/api/matches/" + match_id + "/result";
        g_report_job.Run([body, path] { return Api("POST", path, &body); });
      }
      ImGui::SameLine();
      if (ImGui::Button("Skip (match didn't finish)")) g_online = Online::kIdle;
      ImGui::EndDisabled();
      if (auto r = g_report_job.Take()) {
        Toast(r->ok() ? "Result sent - " + opponent + " will confirm it" : r->error);
        if (r->ok()) g_online = Online::kIdle;
      }
      break;
    }
    case Online::kAwaitConfirm: {
      Section("WAITING FOR THE HOST'S RESULT");
      ImGui::TextWrapped("%s is entering the final score. You'll confirm it here.", opponent.c_str());
      if (Clock::now() >= g_next_poll && !g_poll_job.Busy()) {
        std::string path = "/api/matches/" + match_id;
        g_poll_job.Run([path] { return Api("GET", path); });
        g_next_poll = Clock::now() + std::chrono::seconds(3);
      }
      if (auto r = g_poll_job.Take(); r && r->ok()) {
        if (r->body.value("status", "") == "reported") {
          g_reported = r->body;
          g_online = Online::kConfirm;
        }
      }
      if (ImGui::Button("Stop waiting")) g_online = Online::kIdle;
      break;
    }
    case Online::kConfirm: {
      Section("CONFIRM THE RESULT");
      const int mine = g_reported.value("guest_score", 0), theirs = g_reported.value("host_score", 0);
      ImGui::Text("%s reported: you %d - %d %s", opponent.c_str(), mine, theirs, opponent.c_str());
      ImGui::BeginDisabled(g_report_job.Busy());
      auto answer = [&](bool agree) {
        json body = {{"agree", agree}};
        std::string path = "/api/matches/" + match_id + "/confirm";
        g_report_job.Run([body, path] { return Api("POST", path, &body); });
      };
      if (ImGui::Button("That's right", ImVec2(160, 0))) answer(true);
      ImGui::SameLine();
      if (ImGui::Button("That's wrong", ImVec2(160, 0))) answer(false);
      ImGui::EndDisabled();
      if (auto r = g_report_job.Take()) {
        Toast(r->ok() ? (r->body.value("status", "") == "confirmed" ? "Result confirmed"
                                                                     : "Result disputed - it won't count")
                      : r->error);
        if (r->ok()) g_online = Online::kIdle;
      }
      break;
    }
  }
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
      nhl::stream::Subprocess proc;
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
    else Toast(r->error);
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
  ImGui::SetNextItemWidth(360);
  ImGui::SliderInt("Stream quality (kbps)", &g_cfg.stream_kbps, 2000, 15000);
  ImGui::TextDisabled("Used when you host. Lower it if your guest's picture stutters.");
  if (ImGui::Button("Save")) {
    g_cfg.server = server;
    g_cfg.Save();
    Toast("Settings saved");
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
      g_cfg.token.clear();
      g_cfg.Save();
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

int main(int, char**) {
  g_exe_dir = ExeDir();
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

  if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
  SDL_Window* win = SDL_CreateWindow("NHL Legacy Online", 900, 640, SDL_WINDOW_RESIZABLE);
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
    ImGui::TextUnformatted("NHL Legacy");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.31f, 0.70f, 1, 1), "Online");
    ImGui::PopFont();
    if (!g_cfg.token.empty()) {
      ImGui::SameLine(ImGui::GetWindowWidth() - 200);
      ImGui::TextDisabled("%s", g_cfg.username.c_str());
    }
    if (!g_toast.empty() && Clock::now() - g_toast_at < std::chrono::seconds(8)) {
      ImGui::TextColored(ImVec4(0.85f, 0.80f, 0.45f, 1), "%s", g_toast.c_str());
    } else {
      ImGui::NewLine();
    }

    if (g_cfg.token.empty() && !g_cfg.offline) {
      AccountScreen();
    } else if (ImGui::BeginTabBar("tabs")) {
      if (ImGui::BeginTabItem("Play")) { PlayTab(); ImGui::EndTabItem(); }
      if (ImGui::BeginTabItem("Online")) { OnlineTab(); ImGui::EndTabItem(); }
      if (ImGui::BeginTabItem("Install")) { InstallTab(); ImGui::EndTabItem(); }
      if (ImGui::BeginTabItem("Stats")) { StatsTab(); ImGui::EndTabItem(); }
      if (ImGui::BeginTabItem("Settings")) { SettingsTab(); ImGui::EndTabItem(); }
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
