// Discord Rich Presence over the Discord desktop app's IPC pipe (online/client/social/discord_presence.h).

#include "online/client/social/discord_presence.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <json.hpp>
#include <rex/logging.h>

#include "shared/renderer/core/nhl_settings.h"
#include "online/client/profile/account.h"
#include "online/client/match/live_score.h"
#include "online/client/network/online.h"

namespace nhl::discord_presence {
namespace {

using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

// Discord allows 5 activity updates per 20 s; the clock changes every second, so the
// shown clock may lag by this much.
constexpr auto kSendEvery = std::chrono::seconds(15);
constexpr auto kPollEvery = std::chrono::seconds(2);
constexpr auto kRetryConnectEvery = std::chrono::seconds(20);
// The scoreboard hides during replays, cut scenes and intermissions: still in the match
// for this long after it was last seen (until the main menu shows).
constexpr auto kBoardGrace = std::chrono::seconds(90);

// IPC frame opcodes.
constexpr uint32_t kOpHandshake = 0, kOpFrame = 1, kOpClose = 2, kOpPing = 3, kOpPong = 4;

std::mutex g_mutex;
std::string g_offline_mode;  // "" before any mode menu
bool g_match_loading = false;  // loading hub -> match, including practice without a scoreboard
std::atomic<uint64_t> g_main_menu_count{0};

bool LogOn() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_DISCORD_LOG");
    return v && *v && *v != '0';
  }();
  return on;
}

long long UnixNow() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string Lower(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return out;
}

class Pipe {
 public:
  ~Pipe() { Close(); }
  bool Open() {
    for (int i = 0; i < 10 && handle_ == INVALID_HANDLE_VALUE; ++i) {
      const std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
      // Identification only: whoever owns the pipe can't act as this user.
      handle_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    }
    return handle_ != INVALID_HANDLE_VALUE;
  }
  void Close() {
    if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    handle_ = INVALID_HANDLE_VALUE;
  }
  bool IsOpen() const { return handle_ != INVALID_HANDLE_VALUE; }

  bool Write(uint32_t op, const std::string& json) {
    std::string frame(8, '\0');
    const uint32_t len = uint32_t(json.size());
    std::memcpy(frame.data(), &op, 4);
    std::memcpy(frame.data() + 4, &len, 4);
    frame += json;
    DWORD written = 0;
    if (!WriteFile(handle_, frame.data(), DWORD(frame.size()), &written, nullptr) || written != frame.size()) {
      Close();
      return false;
    }
    return true;
  }

  // One frame if a whole one is waiting (never blocks on an empty pipe).
  std::optional<std::pair<uint32_t, std::string>> TryRead() {
    DWORD available = 0;
    if (!PeekNamedPipe(handle_, nullptr, 0, nullptr, &available, nullptr)) {
      Close();
      return {};
    }
    if (available < 8) return {};
    // Only read once the whole frame is there: a blocking ReadFile on a partly
    // delivered frame would stall this thread.
    uint32_t header[2];
    DWORD got = 0;
    if (!PeekNamedPipe(handle_, header, 8, &got, &available, nullptr) || got != 8 || header[1] > (1u << 20)) {
      Close();
      return {};
    }
    if (available < 8 + header[1]) return {};
    if (!ReadFile(handle_, header, 8, &got, nullptr) || got != 8) {
      Close();
      return {};
    }
    std::string body(header[1], '\0');
    DWORD total = 0;
    while (total < header[1]) {
      if (!ReadFile(handle_, body.data() + total, header[1] - total, &got, nullptr) || !got) {
        Close();
        return {};
      }
      total += got;
    }
    return std::make_pair(header[0], std::move(body));
  }

 private:
  HANDLE handle_ = INVALID_HANDLE_VALUE;
};

// Set when Discord answers an activity with an error: the next ones go without pictures
// (the likeliest thing it refuses) and the activity is sent again.
std::atomic<bool> g_rejected{false};

// Handles what Discord sent (pings, errors, replies); false when it closed the link.
bool Drain(Pipe& pipe) {
  while (pipe.IsOpen()) {
    auto frame = pipe.TryRead();
    if (!frame) break;
    if (frame->first == kOpPing) {
      pipe.Write(kOpPong, frame->second);
    } else if (frame->first == kOpClose) {
      REXLOG_INFO("[discord] Discord closed the link: {}", frame->second.substr(0, 200));
      pipe.Close();
    } else if (frame->second.find("\"evt\":\"ERROR\"") != std::string::npos) {
      REXLOG_WARN("[discord] activity refused: {}", frame->second.substr(0, 300));
      g_rejected.store(true);
    } else if (LogOn()) {
      REXLOG_INFO("[discord] reply {}", frame->second.substr(0, 300));
    }
  }
  return pipe.IsOpen();
}

bool Connect(Pipe& pipe, const std::string& app_id) {
  if (!pipe.Open()) return false;
  if (!pipe.Write(kOpHandshake, Json{{"v", 1}, {"client_id", app_id}}.dump())) return false;
  // Discord answers READY (or closes with an error) within a moment.
  for (int i = 0; i < 50 && pipe.IsOpen(); ++i) {
    if (auto frame = pipe.TryRead()) {
      if (frame->first == kOpFrame && frame->second.find("\"READY\"") != std::string::npos) return true;
      REXLOG_INFO("[discord] handshake refused: {}", frame->second.substr(0, 200));
      pipe.Close();
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  pipe.Close();
  return false;
}

std::string RankPicture(const std::string& server, const std::string& rank) {
  if (server.empty() || rank.empty() || Lower(rank) == "unranked") return "";
  std::string file = Lower(rank);
  std::replace(file.begin(), file.end(), ' ', '-');
  return server + "/ranks/discord/" + file + ".png";  // opaque copies, as the logo
}

// Launcher activity is independent of Discord being enabled, installed or connected.
// Asset callbacks only record state; all HTTP runs here, away from game/render threads.
void RunLauncherActivity() {
  std::string sent_mode;
  bool sent_match = false;
  auto sent_at = Clock::now() - std::chrono::seconds(20);
  auto board_at = Clock::now() - kBoardGrace;
  uint64_t menus_seen = g_main_menu_count.load();
  for (;;) {
    std::this_thread::sleep_for(kPollEvery);
    const auto now = Clock::now();
    std::string mode;
    bool returned_to_menu = false;
    bool match_loading = false;
    {
      std::lock_guard lock(g_mutex);
      const auto menus = g_main_menu_count.load();
      if (menus != menus_seen) {
        returned_to_menu = true;
        menus_seen = menus;
        board_at = now - kBoardGrace;
      }
      mode = g_offline_mode;
      match_loading = g_match_loading;
    }
    // Old scoreboard boxes can remain fresh for 1.5 s after a menu opens.
    if (!returned_to_menu && live_score::Shown()) board_at = now;
    bool in_match = match_loading || now - board_at < kBoardGrace;
    // Blaze owns online activity. Clear the offline report while in an online game.
    if (online::InOnlineGame()) {
      mode.clear();
      in_match = false;
    }
    if (now - sent_at < std::chrono::seconds(5)) continue;
    if (mode == sent_mode && in_match == sent_match && now - sent_at < std::chrono::seconds(20)) continue;
    if (account::PostActivity(mode, in_match)) {
      sent_mode = mode;
      sent_match = in_match;
    }
    // A failed request retries after five seconds, rather than every poll.
    sent_at = now;
  }
}

void Run() {
  std::string app_id;
  if (const char* env = std::getenv("NHL_DISCORD_APP_ID"); env && *env) app_id = env;
  const std::string server = account::MatchServerUrl();
  if (app_id.empty() && server.empty()) {
    REXLOG_INFO("[discord] no Discord application id (NHL_DISCORD_APP_ID, or a match server): presence off");
    return;
  }
  // The server may be down at launch: keep asking, less and less often.
  for (int wait = 30; app_id.empty(); wait = std::min(wait * 2, 600)) {
    if (auto fetched = account::FetchDiscordAppId()) {
      app_id = *fetched;
    } else {
      REXLOG_INFO("[discord] no Discord application id from the match server yet; retrying in {} s", wait);
      std::this_thread::sleep_for(std::chrono::seconds(wait));
    }
  }
  // Pictures are addresses on the match server (Discord shows https images); none without one.
  // rinkside-discord.png is the logo on an opaque dark square: Discord fills a picture's
  // transparent corners with white.
  const std::string large_image = server.empty() ? std::string() : server + "/rinkside-discord.png";
  if (account::Available()) account::RefreshProfile();

  Pipe pipe;
  const long long session_start = UnixNow();
  long long match_start = 0;
  auto next_connect = Clock::now();
  std::optional<Activity> sent;
  auto sent_at = Clock::now() - kSendEvery;
  auto board_at = Clock::now() - kBoardGrace;
  std::optional<live_score::Board> board;
  uint64_t menus_seen = g_main_menu_count.load();
  bool logged_connect = false;
  bool no_pictures = false;  // Discord refused an activity with them

  for (;;) {
    std::this_thread::sleep_for(kPollEvery);
    if (!pipe.IsOpen()) {
      if (Clock::now() < next_connect) continue;
      next_connect = Clock::now() + kRetryConnectEvery;
      if (!Connect(pipe, app_id)) {
        if (!logged_connect) REXLOG_INFO("[discord] Discord isn't running (or refused the app id); retrying");
        logged_connect = true;
        continue;
      }
      REXLOG_INFO("[discord] connected to Discord (application {})", app_id);
      logged_connect = false;
      sent.reset();
    }
    if (!Drain(pipe)) continue;

    // What the player is doing.
    const auto now = Clock::now();
    if (const uint64_t menus = g_main_menu_count.load(); menus != menus_seen) {
      menus_seen = menus;
      board.reset();
      board_at = now - kBoardGrace;
    }
    if (auto shown = live_score::Shown()) {
      board = shown;
      board_at = now;
    }
    const bool in_match = board && now - board_at < kBoardGrace;
    std::string mode;
    if (online::InOnlineGame() && online::OnlineGameMode() >= 0) {
      mode = OnlineModeName(online::OnlineGameMode(), online::EashlRules(), online::LobbySession(),
                            online::ThreeOnThree());
    } else {
      std::lock_guard lock(g_mutex);
      mode = g_offline_mode;
    }
    if (in_match && !match_start) match_start = UnixNow();
    if (!in_match) match_start = 0;

    Activity a;
    if (in_match) {
      a.details = mode.empty() ? "In a match" : mode;
      a.state = board->away + " " + std::to_string(board->away_score) + " - " +
                std::to_string(board->home_score) + " " + board->home + " \xC2\xB7 " + board->period;
      if (!board->clock.empty()) a.state += " " + board->clock;
      a.start_unix = match_start;
    } else {
      a.details = "In the menus";
      a.state = mode;
      a.start_unix = session_start;
    }
    const account::Profile profile = account::GetProfile();
    if (profile.loaded && !profile.username.empty()) {
      a.large_text = profile.username + " on RinkSide";
      a.small_image = RankPicture(server, profile.rank);
      if (!a.small_image.empty())
        a.small_text = profile.rank + " \xC2\xB7 " + std::to_string(profile.rating);
    } else {
      a.large_text = "RinkSide";
    }

    if (g_rejected.exchange(false)) {
      sent.reset();
      no_pictures = true;
    }
    if (no_pictures) a.small_image.clear();
    if (sent && *sent == a) continue;
    if (now - sent_at < kSendEvery) continue;
    static int nonce = 0;
    if (!pipe.Write(kOpFrame,
                    ActivityJson(a, no_pictures ? std::string() : large_image, GetCurrentProcessId(), ++nonce)))
      continue;
    sent = a;
    sent_at = now;
    if (LogOn()) REXLOG_INFO("[discord] activity: {} | {} | {}", a.details, a.state, a.small_text);
  }
}

}  // namespace

bool Enabled() {
  static const bool enabled = [] {
    if (const char* v = std::getenv("NHL_DISCORD"); v && *v) return *v != '0';
    return nhl::LoadDiscordPresence();
  }();
  return enabled;
}

void Start() {
  static std::once_flag started;
  static std::once_flag launcher_started;
  if (account::Available())
    std::call_once(launcher_started, [] { std::thread(RunLauncherActivity).detach(); });
  if (!Enabled()) {
    REXLOG_INFO("[discord] Rich Presence off (setting discord_presence)");
    return;
  }
  std::call_once(started, [] { std::thread(Run).detach(); });
}

void OnAssetOpen(std::string_view path) {
  const auto lower = Lower(path);
  if (lower.find("loadingscreenhub.big") != std::string::npos) {
    std::lock_guard lock(g_mutex);
    g_match_loading = true;
    return;
  }
  if (lower.find("nhlmainmenubackground.big") != std::string::npos) {
    std::lock_guard lock(g_mutex);
    g_offline_mode.clear();
    g_match_loading = false;
    g_main_menu_count.fetch_add(1);
    return;
  }
  std::string mode = ModeForAssetPath(path);
  if (mode.empty()) return;
  std::lock_guard lock(g_mutex);
  if (mode != g_offline_mode && LogOn()) REXLOG_INFO("[discord] mode menus: {}", mode);
  g_offline_mode = std::move(mode);
  g_match_loading = false;
  g_main_menu_count.fetch_add(1);  // returning to a mode's menus ends its match too
}

std::string ModeForAssetPath(std::string_view path) {
  std::string p = Lower(path);
  std::replace(p.begin(), p.end(), '/', '\\');
  if (p.find("modeentry.big") == std::string::npos) return "";
  // game\screens\<folder>\[...]modeentry.big
  static const struct {
    const char* folder;
    const char* mode;
  } kModes[] = {
      {"\\screens\\playnow\\", "Play Now"},          {"\\screens\\pro\\", "Be a Pro"},
      {"\\screens\\dynasty\\", "Be a GM"},           {"\\screens\\tournament\\", "Playoffs"},
      {"\\screens\\shootout\\", "Shootout"},         {"\\screens\\winterclassic\\", "Winter Classic"},
      {"\\screens\\practice\\", "Practice"},         {"\\screens\\classicmode\\", "Classic Mode"},
      {"\\screens\\cards\\", "Hockey Ultimate Team"},
  };
  for (const auto& m : kModes)
    if (p.find(m.folder) != std::string::npos) return m.mode;
  return "";
}

std::string OnlineModeName(int osdk_game_mode, bool eashl, bool lobby_session, bool three_on_three) {
  switch (osdk_game_mode) {
    case 1:
      return "Online Versus";
    case 3:
      if (three_on_three) return "EASHL 3 on 3";
      if (eashl) return lobby_session ? "EASHL Lobby" : "EASHL Drop-In";
      return "Online Team Play";
    case 5:
      return "EASHL Club";
    case 6:
      return "Hockey Ultimate Team";
    default:
      return osdk_game_mode < 0 ? "" : "Online";
  }
}

std::string ActivityJson(const Activity& a, const std::string& large_image_url, unsigned long pid, int nonce) {
  Json activity;
  if (!a.details.empty()) activity["details"] = a.details;
  if (!a.state.empty()) activity["state"] = a.state;
  if (!large_image_url.empty()) {
    Json assets{{"large_image", large_image_url}};
    if (!a.large_text.empty()) assets["large_text"] = a.large_text;
    if (!a.small_image.empty()) {
      assets["small_image"] = a.small_image;
      if (!a.small_text.empty()) assets["small_text"] = a.small_text;
    }
    activity["assets"] = std::move(assets);
  }
  if (a.start_unix) activity["timestamps"] = Json{{"start", a.start_unix}};
  return Json{{"cmd", "SET_ACTIVITY"},
              {"args", Json{{"pid", pid}, {"activity", std::move(activity)}}},
              {"nonce", std::to_string(nonce)}}
      .dump();
}

}  // namespace nhl::discord_presence
