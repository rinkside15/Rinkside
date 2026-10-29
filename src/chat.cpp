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

namespace nhl::chat {
namespace {

constexpr size_t kHistory = 50;
// The global room is polled this often while it is the current room.
constexpr auto kPollEvery = std::chrono::seconds(2);
// Back in the menus after this long away: what arrived meanwhile is history,
// shown in the open box but not popped up.
constexpr auto kAwayIsHistory = std::chrono::seconds(10);

std::mutex g_mutex;
std::deque<Message> g_messages;  // the game room
std::deque<Message> g_global;    // the global room
std::deque<std::string> g_outgoing;
std::atomic<uint64_t> g_revision{0};
std::atomic<bool> g_connected{false};
std::atomic<int> g_room{int(Room::kNone)};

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

void Add(std::deque<Message>& room, std::string from, std::string text, bool mine,
         std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now()) {
  std::lock_guard lock(g_mutex);
  room.push_back({std::move(from), std::move(text), mine, at});
  while (room.size() > kHistory) room.pop_front();
  g_revision.fetch_add(1, std::memory_order_relaxed);
}

bool SameName(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

// The global room's thread: polls the server while the room is current, sends
// what the player typed there. Started with the first CurrentRoom() that finds
// the player signed in.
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
    std::optional<std::chrono::steady_clock::time_point> away_since;
    for (;;) {
      std::deque<std::string> sending;
      {
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, kPollEvery, [this] { return !outgoing_.empty(); });
        sending.swap(outgoing_);
      }
      const bool here = CurrentRoom() == Room::kGlobal;
      for (const std::string& text : sending)
        if (!nhl::account::SendGlobalChat(text)) Add(g_global, "RinkSide", "Message not sent: can't reach the server", false);
      const auto now = std::chrono::steady_clock::now();
      if (!here) {
        if (loaded && !away_since) away_since = now;
        continue;
      }
      auto page = nhl::account::FetchGlobalChat(last);
      if (!page) continue;
      // The first page, and lines that came while the player was away, are
      // history: in the room's list but not popped up on the screen.
      const bool history = !loaded || (away_since && now - *away_since > kAwayIsHistory);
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
      away_since.reset();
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

}  // namespace

Room CurrentRoom() {
  Room room = Room::kNone;
  if (!Enabled()) {
  } else if (Echo() || (nhl::online::Enabled() && g_connected.load(std::memory_order_relaxed))) {
    room = Room::kGame;
  } else if (nhl::account::Available() && !nhl::frame_pacing::InGameplay()) {
    room = Room::kGlobal;
    Global().Start();
  }
  if (g_room.exchange(int(room), std::memory_order_relaxed) != int(room))
    g_revision.fetch_add(1, std::memory_order_relaxed);
  return room;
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

std::vector<Message> Recent(size_t max) {
  const bool global = CurrentRoom() == Room::kGlobal;
  std::lock_guard lock(g_mutex);
  const auto& room = global ? g_global : g_messages;
  const size_t first = room.size() > max ? room.size() - max : 0;
  return {room.begin() + first, room.end()};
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

}  // namespace nhl::chat
