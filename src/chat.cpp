#include "src/chat.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#include <rex/logging.h>

#include "src/account.h"
#include "src/chat_filter.h"
#include "src/frame_pacing.h"
#include "src/online/online.h"
#ifdef NHL_HAVE_VULKAN_BACKEND
#include "src/voice.h"
#endif

namespace nhl::chat {
namespace {

constexpr size_t kHistory = 50;
// The global room is polled this often while the player is signed in.
constexpr auto kPollEvery = std::chrono::seconds(2);

std::mutex g_mutex;
std::deque<Message> g_messages;  // the game room
std::deque<Message> g_global;    // the global room
std::deque<std::string> g_outgoing;
std::atomic<uint64_t> g_revision{0};
std::atomic<uint64_t> g_game_count{0}, g_global_count{0};
std::atomic<bool> g_connected{false};
std::atomic<int> g_room{int(Room::kNone)};
std::atomic<int> g_selected{int(Room::kGlobal)};
std::atomic<bool> g_game_was_open{false};
// A match is loading or being played (InMatch); when gameplay was last on screen.
std::atomic<bool> g_in_match{false};
std::atomic<int64_t> g_last_play_ms{0};
constexpr int64_t kNoPlayEndsMatchMs = 5 * 60 * 1000;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool Flag(const char* name, bool fallback) {
  const char* v = std::getenv(name);
  if (!v || !*v) return fallback;
  return std::strcmp(v, "0") != 0;
}

bool Echo() {
  static const bool on = Flag("NHL_CHAT_ECHO", false);
  return on;
}

const std::string& LocalName() {
  static const std::string name = [] {
    const char* v = std::getenv("NHL_PROFILE_NAME");
    return std::string(v && *v ? v : "You");
  }();
  return name;
}

// Printable ASCII only (the game's peer messages and our font), trimmed and
// clamped to kMaxLength.
std::string Clean(std::string_view text) {
  std::string out;
  for (char c : text) {
    if (out.size() >= kMaxLength) break;
    if (c >= 0x20 && c < 0x7F) out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  size_t lead = 0;
  while (lead < out.size() && out[lead] == ' ') ++lead;
  return out.substr(lead);
}

// A line at the epoch is history: in the room's list, never popped up or counted unread.
void Add(std::deque<Message>& room, std::string from, std::string text, bool mine,
         std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now()) {
  const bool global = &room == &g_global;
  std::lock_guard lock(g_mutex);
  room.push_back({std::move(from), std::move(text), mine, at, global ? Room::kGlobal : Room::kGame});
  while (room.size() > kHistory) room.pop_front();
  if (at != std::chrono::steady_clock::time_point{})
    (global ? g_global_count : g_game_count).fetch_add(1, std::memory_order_relaxed);
  g_revision.fetch_add(1, std::memory_order_relaxed);
}

bool SameName(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

bool Enabled();
bool SignedIn();

// The global room's thread: polls the server while the player is signed in
// (lines that come during a match are kept as history: the room is closed
// then), sends what the player typed there. Started with the first
// CurrentRoom() that finds the player signed in.
class GlobalRoom {
 public:
  void Start() {
    std::call_once(started_, [this] { std::thread([this] { Run(); }).detach(); });
  }
  void Send(std::string text) {
    {
      std::lock_guard lock(mutex_);
      if (outgoing_.size() < 8) outgoing_.push_back(std::move(text));
    }
    wake_.notify_one();
  }

 private:
  void Run() {
    uint64_t last = 0;
    bool loaded = false;
    for (;;) {
      std::deque<std::string> sending;
      {
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, kPollEvery, [this] { return !outgoing_.empty(); });
        sending.swap(outgoing_);
      }
      for (const std::string& text : sending)
        if (!nhl::account::SendGlobalChat(text)) Add(g_global, "RinkSide", "Message not sent: can't reach the server", false);
      if (!SignedIn()) continue;
      const auto now = std::chrono::steady_clock::now();
      auto page = nhl::account::FetchGlobalChat(last);
      if (!page) continue;
      // The first page is history: in the room's list but not popped up on
      // the screen. So is what comes during a match, when the room is closed.
      const bool history = !loaded || InMatch();
      for (const auto& line : page->lines) {
        std::string text = Censor(Clean(line.text));
        std::string from = Clean(line.from);
        if (text.empty()) continue;
        if (!history) REXLOG_INFO("[chat] global line from {} ({} chars)", from, text.size());
        Add(g_global, from.empty() ? "Player" : from, std::move(text), SameName(from, LocalName()),
            history ? std::chrono::steady_clock::time_point{} : now);
      }
      if (!loaded) REXLOG_INFO("[chat] global room: {} recent lines", page->lines.size());
      last = std::max(last, page->last);
      loaded = true;
    }
  }

  std::once_flag started_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::string> outgoing_;
};

GlobalRoom& Global() {
  static GlobalRoom* room = new GlobalRoom;  // its thread outlives exit
  return *room;
}

bool Enabled() {
  static const bool enabled = Flag("NHL_CHAT", true);
  return enabled;
}

bool SignedIn() { return Enabled() && nhl::account::Available(); }

void SetInMatch(bool in_match, const char* why) {
  if (in_match) g_last_play_ms.store(NowMs(), std::memory_order_relaxed);
  if (g_in_match.exchange(in_match, std::memory_order_relaxed) == in_match) return;
  // The box talks to the game room through the match and its post-game screens.
  if (in_match) g_selected.store(int(Room::kGame), std::memory_order_relaxed);
  REXLOG_INFO("[chat] {} ({}): global room {}", in_match ? "match on" : "match over", why,
              in_match ? "closed" : "open");
  g_revision.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

bool InMatch() {
  if (!g_in_match.load(std::memory_order_relaxed)) return false;
  const int64_t now = NowMs();
  if (nhl::frame_pacing::InGameplay())
    g_last_play_ms.store(now, std::memory_order_relaxed);
  else if (now - g_last_play_ms.load(std::memory_order_relaxed) > kNoPlayEndsMatchMs)
    SetInMatch(false, "no gameplay for 5 min");
  return g_in_match.load(std::memory_order_relaxed);
}

void OnAssetOpen(std::string_view path) {
  std::string p(path);
  for (char& c : p) c = char(std::tolower(static_cast<unsigned char>(c)));
  if (p.find("loadingscreenhub.big") != std::string::npos) return SetInMatch(true, "loading screen");
  // The match is over: online post-game, back in the menus, or a mode's end (a season's
  // calendar, the end-of-mode screen).
  for (const char* end : {"onlinepostgame.big", "nhlmainmenubackground.big", "modeentry.big", "endofmode.big",
                          "dm37_calendar.big"})
    if (p.find(end) != std::string::npos) return SetInMatch(false, end);
}

bool GameOpen() {
  return Enabled() && (Echo() || (nhl::online::Enabled() && g_connected.load(std::memory_order_relaxed)));
}

bool GlobalOpen() { return SignedIn() && !InMatch(); }

Room CurrentRoom() {
  const bool game = GameOpen(), global = GlobalOpen();
  if (SignedIn()) Global().Start();
  // A new session opens on its game room.
  if (g_game_was_open.exchange(game, std::memory_order_relaxed) != game && game)
    g_selected.store(int(Room::kGame), std::memory_order_relaxed);
  Room room = Room(g_selected.load(std::memory_order_relaxed));
  if (room == Room::kGame && !game) room = Room::kGlobal;
  if (room == Room::kGlobal && !global) room = game ? Room::kGame : Room::kNone;
  if (g_room.exchange(int(room), std::memory_order_relaxed) != int(room))
    g_revision.fetch_add(1, std::memory_order_relaxed);
  return room;
}

void Select(Room room) {
  if (room == Room::kNone) return;
  g_selected.store(int(room), std::memory_order_relaxed);
  CurrentRoom();
}

uint64_t Count(Room room) {
  return (room == Room::kGlobal ? g_global_count : g_game_count).load(std::memory_order_relaxed);
}

bool Available() { return CurrentRoom() != Room::kNone; }

void Post(std::string_view typed) {
  std::string text = Censor(Clean(typed));
  if (text.empty()) return;
  const Room room = CurrentRoom();
  if (room == Room::kGlobal) {
    REXLOG_INFO("[chat] global line queued ({} chars)", text.size());
    Global().Send(std::move(text));
    return;
  }
  if (room != Room::kGame) return;
  Add(g_messages, LocalName(), text, true);
  if (Echo()) {
    std::thread([text] {
      std::this_thread::sleep_for(std::chrono::milliseconds(700));
      Received("Opponent", text);
    }).detach();
    return;
  }
  REXLOG_INFO("[chat] line queued ({} chars)", text.size());
  std::lock_guard lock(g_mutex);
  if (g_outgoing.size() < 8) g_outgoing.push_back(std::move(text));
}

// A line from a player muted in the F1 menu's Match page (src/voice.h), never one's own.
static bool Hidden(const Message& m) {
#ifdef NHL_HAVE_VULKAN_BACKEND
  return !m.mine && nhl::voice::IsMuted(m.from);
#else
  (void)m;
  return false;
#endif
}

std::vector<Message> Recent(Room which, size_t max) {
  const bool game = GameOpen(), global = GlobalOpen();
  std::vector<Message> out;
  std::lock_guard lock(g_mutex);
  // The newest `max` lines, leaving out those of players this one muted (F1 > Match): muting
  // hides a player's messages, those already there too.
  auto take = [&](const std::deque<Message>& room) {
    size_t kept = 0;
    auto first = room.end();
    while (first != room.begin() && kept < max) {
      --first;
      if (!Hidden(*first)) ++kept;
    }
    for (auto it = first; it != room.end(); ++it)
      if (!Hidden(*it)) out.push_back(*it);
  };
  if ((which == Room::kGame || which == Room::kNone) && game) take(g_messages);
  if ((which == Room::kGlobal || which == Room::kNone) && global) take(g_global);
  if (which == Room::kNone) {
    std::stable_sort(out.begin(), out.end(), [](const Message& a, const Message& b) { return a.at < b.at; });
    if (out.size() > max) out.erase(out.begin(), out.end() - max);
  }
  return out;
}

uint64_t Revision() { return g_revision.load(std::memory_order_relaxed); }

std::optional<std::string> TakeOutgoing() {
  std::lock_guard lock(g_mutex);
  if (g_outgoing.empty()) return {};
  std::string text = std::move(g_outgoing.front());
  g_outgoing.pop_front();
  return text;
}

void Received(std::string_view from, std::string_view text) {
  // Filtered here too: the other side may run an older build or none at all.
  std::string clean = Censor(Clean(text));
  if (clean.empty()) return;
  std::string name = Clean(from);
  // The sender and length only: chat text is never logged.
  REXLOG_INFO("[chat] line from {} ({} chars)", name, clean.size());
  Add(g_messages, name.empty() ? "Player" : std::move(name), std::move(clean), false);
}

void SetConnected(bool connected) {
  if (g_connected.exchange(connected, std::memory_order_relaxed) && !connected) Clear();
}

void Clear() {
  std::lock_guard lock(g_mutex);
  g_messages.clear();
  g_outgoing.clear();
  g_revision.fetch_add(1, std::memory_order_relaxed);
}

bool Connected() { return Echo() || g_connected.load(std::memory_order_relaxed); }

bool CanSend() { return Connected() || CurrentRoom() == Room::kGlobal; }

namespace {
std::mutex g_notice_mutex;
std::string g_notice, g_notice_title;
}  // namespace

std::string UpdateNotice(std::string* title) {
  static std::once_flag started;
  std::call_once(started, [] {
    const char* version = std::getenv("NHL_RINKSIDE_VERSION");
    if (!version || !*version) return;  // not started by a release's launcher
    const char* platform = std::getenv("NHL_RINKSIDE_PLATFORM");
    // NHL_UPDATE_POLL_S (dev, test rigs): seconds between asks instead of 60.
    const char* poll_env = std::getenv("NHL_UPDATE_POLL_S");
    const int poll = poll_env && std::atoi(poll_env) > 0 ? std::atoi(poll_env) : 60;
    std::thread([v = std::string(version), p = std::string(platform && *platform ? platform : "windows"), poll] {
      for (;;) {
        if (auto notice = nhl::account::FetchUpdateNotice(v, p)) {
          std::lock_guard lock(g_notice_mutex);
          if (notice->text != g_notice && !notice->text.empty()) REXLOG_INFO("[update] {}", notice->text);
          g_notice = Clean(notice->text);
          g_notice_title = Clean(notice->title);
        }
        std::this_thread::sleep_for(std::chrono::seconds(poll));
      }
    }).detach();
  });
  std::lock_guard lock(g_notice_mutex);
  if (title) *title = g_notice_title.empty() ? "New update available" : g_notice_title;
  return g_notice;
}

}  // namespace nhl::chat
