#include "src/chat.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include <rex/logging.h>

#include "src/chat_filter.h"
#include "src/online/online.h"

namespace nhl::chat {
namespace {

constexpr size_t kHistory = 50;

std::mutex g_mutex;
std::deque<Message> g_messages;
std::deque<std::string> g_outgoing;
std::atomic<uint64_t> g_revision{0};
std::atomic<bool> g_connected{false};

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

void Add(std::string from, std::string text, bool mine) {
  std::lock_guard lock(g_mutex);
  g_messages.push_back({std::move(from), std::move(text), mine, std::chrono::steady_clock::now()});
  while (g_messages.size() > kHistory) g_messages.pop_front();
  g_revision.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

bool Available() {
  static const bool enabled = Flag("NHL_CHAT", true);
  return enabled && (Echo() || nhl::online::Enabled());
}

void Post(std::string_view typed) {
  std::string text = Censor(Clean(typed));
  if (text.empty()) return;
  Add(LocalName(), text, true);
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
  std::lock_guard lock(g_mutex);
  const size_t first = g_messages.size() > max ? g_messages.size() - max : 0;
  return {g_messages.begin() + first, g_messages.end()};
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
  Add(name.empty() ? "Player" : std::move(name), std::move(clean), false);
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

}  // namespace nhl::chat
