// Observer feeder (spec 6.3, r8 "Decode and merge"): the relay's TICK frames become the merged
// 0xFC records a player's copy would push into the OnlineControllerUpdateQueue (OCUQ).
//
// A stream thread holds the TCP link to the relay (NHL_OBSERVER_STREAM): it sends the hello
// "RSOBS 1 <token>\n", waits for "OK", then parses frames into a queue. It never touches guest
// memory. The game thread takes the frames in the merge hook (sub_8313EA38, which runs in the
// net pump once StartMatch has installed the OCUQ):
// - per relay slot, SlotRules (observer.h) picks the wire bytes or the drop;
// - wire bytes are decoded (sub_831454F8) and unpacked (sub_83145230) against a feeder-owned
//   previous-state record per game index, as the QueueManager handler sub_8313E540 does; a drop
//   is a zeroed record with byte3 = 2 and drop mask +0xA = 1 << game index (r8 finding 15);
// - while every QueueManager slot (QM+0x4C[i] != -1, i < QM+0x44) has a record queued, the
//   first is the base and the others fold in with sub_831456F0, in slot order, as the stock
//   merge does; byte3 = 2 and the record goes through the OCUQ push (vfn 0x14, sub_8313DA90).
// Records start zeroed, never from sub_8313A500, which marks this copy's own slot valid (the
// phantom entry, r8 finding 8).
//
// Mid-match join (contract C3): the relay sends the whole match from its first TICK, then
// live frames held back by the game's delay, and a LIVE frame (the newest tick it may send)
// once a second. Frames are decoded only as the merge needs them, so a long backlog costs
// neither a stall nor memory. While the sim is more than 2 s behind LIVE the guest clock runs
// x8 (rex::chrono::Clock, as src/fast_boot.cpp on exp/launch-speed) and the render thread is
// throttled; it is back at x1 within 1 s of LIVE. The OCUQ never holds more than kMaxAhead
// records (plan 6.1 fallback; its own capacity is 400, r8 finding 9).
//
// End of match (r8 finding 25, open question 9): at the end-of-match switch (facade+0xCC == 9)
// players' copies stop the merge (QM+0x40 = 1) and push their own records straight into the
// OCUQ; the relay gets no more input. The observer does the same with empty records, so its
// sim plays on to the final horn and the stock post-game.
//
// Self-check (spec 6.3): a decoded input with byte1 bit 0x80 carries sync records after its
// first d[0] bytes, up to the decoded length (sub_832107D8, called by the stock handler
// sub_8313E540 with the decoder's return value). They are compared with the records this
// copy's sim makes (sub_8320EDB0) by game time.

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/chrono/clock.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/observer.h"
#include "src/online/observer_modes.h"  // G2

REX_EXTERN(__imp__sub_83367988);

namespace {

using nhl::observer::Contribution;
using nhl::observer::SlotRules;
using nhl::observer::SyncCheck;
using nhl::observer::SyncMismatch;
using nhl::observer::SyncRecord;
using nhl::observer::TickFrame;

constexpr uint32_t kOcuq = 0x83C17054;    // u32: the OCUQ
constexpr uint32_t kOcuqFrames = 0x10;    // OCUQ: queued frames (2 per record)
constexpr uint32_t kFacade = 0x83C175CC;  // u32: the 'OnlineGame' facade
constexpr uint32_t kFacadeQm = 0x10, kFacadeState = 0xCC;
constexpr uint32_t kMatchOver = 9;        // facade state at the end-of-match switch (sub_83149130)
constexpr uint32_t kQmStopped = 0x40;     // QM byte: merge stopped (0x831429BC)
constexpr uint32_t kRecord = 0xFC;        // merged record size
constexpr uint32_t kQmCount = 0x44, kQmSlots = 0x4C;
constexpr uint32_t kMaxWire = 0x200;
constexpr uint32_t kLogEvery = 300;
constexpr uint32_t kMaxAhead = 600;       // records queued in the OCUQ, at most
constexpr size_t kDepth = 32;             // decoded records kept ready per slot
constexpr uint32_t kIdleFrames = 4;       // end of match: keep this many frames queued
constexpr double kFastScale = 8.0;
constexpr auto kThrottle = std::chrono::milliseconds(50);  // per render frame while fast

// Stream thread -> game thread.
std::mutex g_mutex;
std::deque<TickFrame> g_frames;
std::deque<nhl::observer::LobbyFrame> g_lobby;  // C3b, in stream order
std::vector<uint8_t> g_snap;                    // the newest faceoff checkpoint (SNAP), by its X
std::atomic<uint32_t> g_live{0};

// A checkpoint's X (src/online/c1.h: "RSC1", version, X, ...).
uint32_t SnapX(const std::vector<uint8_t>& c) {
  return c.size() < 12 ? 0 : uint32_t(c[8]) | uint32_t(c[9]) << 8 | uint32_t(c[10]) << 16 | uint32_t(c[11]) << 24;
}

// Game thread only.
using Record = std::array<uint8_t, kRecord>;
struct Queued {
  Record r;
  uint32_t n = 0;  // the relay tick it came from
};
SlotRules g_rules;
std::array<std::deque<Queued>, 12> g_queue;
std::array<int32_t, 12> g_map;
uint32_t g_pushed_n = 0;  // relay tick of the last record pushed
bool g_over = false;
bool g_started = false;  // a StartMatch has installed the OCUQ
std::atomic<bool> g_fast{false};

// Sim thread (own records) and game thread (players'): under g_sync_mutex.
std::mutex g_sync_mutex;
SyncCheck g_sync;
uint64_t g_mismatches = 0;
// Guest scratch: 12 previous-state records, then decode, unpack, merge and wire buffers.
uint32_t g_mem = 0;
constexpr uint32_t kPrev = 0, kDecode = 12 * 0x100, kOut = kDecode + 0x200, kMerge = kOut + 0x100,
                   kFoldA = kMerge + 0x100, kWire = kFoldA + 0x100, kMemSize = kWire + kMaxWire;
uint64_t g_records = 0, g_frames_done = 0;
bool g_stuck_logged = false;

bool ParseAddress(const char* text, sockaddr_in& out) {
  std::string s = text ? text : "";
  const size_t colon = s.rfind(':');
  if (colon == std::string::npos) return false;
  out = {};
  out.sin_family = AF_INET;
  out.sin_port = htons(uint16_t(std::atoi(s.c_str() + colon + 1)));
  return inet_pton(AF_INET, s.substr(0, colon).c_str(), &out.sin_addr) == 1 && out.sin_port;
}

bool ReadExact(SOCKET s, uint8_t* p, size_t n) {
  while (n) {
    const int got = recv(s, reinterpret_cast<char*>(p), int(n), 0);
    if (got <= 0) return false;
    p += got;
    n -= size_t(got);
  }
  return true;
}

// The current stream: a new one (or a stop) bumps the generation, closes the socket, and the
// old thread drops whatever it still reads.
std::atomic<uint32_t> g_gen{0};
std::mutex g_socket_mutex;
SOCKET g_socket = INVALID_SOCKET;

bool Current(uint32_t gen) { return g_gen.load() == gen; }

// Keeps `s` as the stream's socket unless a stop came first.
bool Own(uint32_t gen, SOCKET s) {
  std::lock_guard lock(g_socket_mutex);
  if (!Current(gen)) return false;
  g_socket = s;
  return true;
}

// Connects and sends the hello until the relay answers OK; then reads frames until EOF.
void StreamThread(uint32_t gen, std::string target, std::string token, bool wait) {
  if (wait) std::this_thread::sleep_for(std::chrono::seconds(5));  // started at static init: let logging start
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  sockaddr_in relay{}, local{};
  if (!ParseAddress(target.c_str(), relay) || token.empty()) {
    REXLOG_ERROR("[observer] a stream address (ip:port) and a token are needed: no input stream");
    return;
  }
  const char* local_ip = std::getenv("NHL_ONLINE_IP");
  const bool bind_local = local_ip && inet_pton(AF_INET, local_ip, &local.sin_addr) == 1;
  local.sin_family = AF_INET;
  const std::string hello = "RSOBS 1 " + token + "\n";

  while (Current(gen)) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (!Own(gen, s)) {
      closesocket(s);
      return;
    }
    const DWORD hello_timeout_ms = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&hello_timeout_ms), sizeof hello_timeout_ms);
    std::string answer;
    bool ok = false;
    if ((!bind_local || bind(s, reinterpret_cast<sockaddr*>(&local), sizeof local) == 0) &&
        connect(s, reinterpret_cast<sockaddr*>(&relay), sizeof relay) == 0 &&
        send(s, hello.data(), int(hello.size()), 0) == int(hello.size())) {
      char c;
      while (answer.size() < 64 && recv(s, &c, 1, 0) == 1 && c != '\n') answer += c;
      ok = answer == "OK";
    }
    if (!ok) {
      if (Current(gen)) REXLOG_WARN("[observer] stream {}: {}", target, answer.empty() ? "no answer" : answer);
      if (Own(gen, INVALID_SOCKET)) closesocket(s);
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }
    REXLOG_INFO("[observer] stream {} open", target);
    const DWORD none = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&none), sizeof none);
    std::vector<uint8_t> buf;
    uint64_t frames = 0;
    for (;;) {
      uint8_t len_bytes[4];
      if (!ReadExact(s, len_bytes, 4)) break;
      const uint32_t len = uint32_t(len_bytes[0]) | uint32_t(len_bytes[1]) << 8 | uint32_t(len_bytes[2]) << 16 |
                           uint32_t(len_bytes[3]) << 24;
      if (len == 0 || len > (1u << 20)) break;
      buf.resize(len);
      if (!ReadExact(s, buf.data(), len)) break;
      uint32_t live = 0;
      nhl::observer::LobbyFrame lobby;
      TickFrame f;
      std::lock_guard lock(g_mutex);
      if (!Current(gen)) break;
      if (nhl::observer::ParseLive(buf.data(), len, live)) {
        g_live.store(live, std::memory_order_relaxed);
      } else if (nhl::observer::ParseLobby(buf.data(), len, lobby)) {
        g_lobby.push_back(std::move(lobby));
      } else if (nhl::observer::ParseTick(buf.data(), len, f)) {
        ++frames;
        g_frames.push_back(std::move(f));
      } else if (buf[0] == 4 && len >= 13) {
        // The relay sends the newest first, then each again in the log: keep the newest.
        std::vector<uint8_t> snap(buf.begin() + 1, buf.end());
        if (g_snap.empty() || SnapX(snap) > SnapX(g_snap)) {
          REXLOG_INFO("[observer] stream checkpoint for record {} ({} bytes)", SnapX(snap), snap.size());
          g_snap = std::move(snap);
        }
      } else if (buf[0] <= 4) {
        REXLOG_WARN("[observer] malformed frame type {} ({} bytes)", buf[0], len);
      }
    }
    // A reconnect would replay the match from its start, so the stream ends here.
    REXLOG_WARN("[observer] stream closed after {} frames{}", frames, Current(gen) ? ": no more input" : " (stopped)");
    if (Own(gen, INVALID_SOCKET)) closesocket(s);
    return;
  }
}
// Calls a guest function with its own frame below the caller's stack.
PPCContext GuestCall(PPCContext& ctx, uint8_t* base) {
  PPCContext c = ctx;
  c.r1.u64 = (ctx.r1.u32 - 0x100) & ~0xFu;
  REX_STORE_U32(c.r1.u32, ctx.r1.u32);
  return c;
}

SyncRecord LoadSync(uint8_t* base, uint32_t p) {
  return {REX_LOAD_U8(p), REX_LOAD_U32(p + 4), REX_LOAD_U32(p + 8)};
}

void LogMismatches(const std::vector<SyncMismatch>& found, uint64_t compared) {
  for (const SyncMismatch& m : found) {
    // Once a copy drifts every record differs: the first few, then one in 100.
    if (++g_mismatches <= 20 || g_mismatches % 100 == 0)
      REXLOG_WARN("[observer] sync mismatch idx={} relay slot {}: mine tag {} state {:#x}, theirs tag {} state "
                  "{:#x} ({} mismatches in {} compared)",
                  m.mine.time, m.slot, m.mine.tag, m.mine.state, m.theirs.tag, m.theirs.state, g_mismatches,
                  compared);
  }
  static uint64_t reported = 0;
  if (compared >= reported + 500) {
    reported = compared;
    REXLOG_INFO("[observer] self-check: {} records compared, {} differed", compared, g_mismatches);
  }
}

// The decoded input at g_mem + kDecode, `size` bytes: its sync records, if it carries any.
void CheckTail(uint8_t* base, uint8_t slot, uint32_t size) {
  const uint32_t d = g_mem + kDecode;
  const uint32_t head = REX_LOAD_U8(d);
  if (!(REX_LOAD_U8(d + 1) & 0x80) || size > 0x200 || size <= head) return;
  std::lock_guard lock(g_sync_mutex);
  for (uint32_t p = d + head; p + 12 <= d + size; p += 12) {
    const auto found = g_sync.Player(slot, LoadSync(base, p));
    LogMismatches(found, g_sync.Compared());
  }
}

void Queue(PPCContext& ctx, uint8_t* base, const Contribution& in, uint32_t n) {
  const int32_t g = in.slot < 12 ? g_map[in.slot] : -1;
  if (g < 0 || g >= 12) {
    static bool logged = false;
    if (!logged) REXLOG_WARN("[observer] relay slot {} has no game index: its input is ignored", in.slot);
    logged = true;
    return;
  }
  Queued q{{}, n};
  Record& r = q.r;
  if (in.drop) {
    r[3] = 2;
    r[0xA] = uint8_t((1u << g) >> 8);
    r[0xB] = uint8_t(1u << g);
    REXLOG_INFO("[observer] relay slot {} (game index {}) dropped at tick {}", in.slot, g, n);
  } else {
    if (in.bytes.size() > kMaxWire) {
      REXLOG_WARN("[observer] {}-byte input from slot {} skipped", in.bytes.size(), in.slot);
      return;
    }
    std::memcpy(REX_RAW_ADDR(g_mem + kWire), in.bytes.data(), in.bytes.size());
    std::memset(REX_RAW_ADDR(g_mem + kDecode), 0, 0x200);
    std::memset(REX_RAW_ADDR(g_mem + kOut), 0, 0x100);
    PPCContext c = GuestCall(ctx, base);
    c.r3.u64 = g_mem + kDecode;
    c.r4.u64 = g_mem + kWire;
    c.r5.u64 = in.bytes.size();
    sub_831454F8(c, base);
    // Read before the unpack; the stock handler reads it after (HYPOTHESIS: the unpack
    // does not write the decoded buffer).
    CheckTail(base, in.slot, c.r3.u32);
    c.r3.u64 = g_mem + kDecode;
    c.r4.u64 = g_mem + kPrev + 0x100 * uint32_t(g);
    c.r5.u64 = g_mem + kOut;
    sub_83145230(c, base);
    std::memcpy(r.data(), REX_RAW_ADDR(g_mem + kOut), kRecord);
  }
  g_queue[g].push_back(q);
}

// Takes one frame from the stream; false when none is waiting.
bool ApplyFrame(PPCContext& ctx, uint8_t* base) {
  TickFrame f;
  {
    std::lock_guard lock(g_mutex);
    if (g_frames.empty()) return false;
    f = std::move(g_frames.front());
    g_frames.pop_front();
  }
  ++g_frames_done;
  // G2: Versus/HUT take the 2-player comm's rules (observer_versus.cpp).
  const bool pair = nhl::observer::PairComm(base);
  for (const Contribution& c : pair ? nhl::observer::ApplyPair(f) : g_rules.Apply(f)) Queue(ctx, base, c, f.n);
  return true;
}

uint32_t QueuedRecords(uint8_t* base, uint32_t ocuq) { return REX_LOAD_U32(ocuq + kOcuqFrames) / 2; }

// C3b: hands over the stream's lobby messages up to relay tick `sim` (all of them with
// `all`), in stream order. Released when the sim has reached the message's tick, not when its
// record was pushed: the OCUQ can hold hundreds of records, and a player applies a lobby
// message as it arrives, a few records after the round's input.
void ReleaseLobby(uint32_t sim, bool all) {
  std::deque<nhl::observer::LobbyFrame> ready;
  {
    std::lock_guard lock(g_mutex);
    while (!g_lobby.empty() && (all || g_lobby.front().n <= sim)) {
      ready.push_back(std::move(g_lobby.front()));
      g_lobby.pop_front();
    }
  }
  for (auto& m : ready) {
    REXLOG_INFO("[observer] stream lobby message: tick {}, relay slot {}, {} bytes, sim at {}", m.n, m.slot,
                m.bytes.size(), sim);
    nhl::observer::InjectLobby(std::move(m.bytes));
  }
}

void SetFast(bool fast) {
  if (g_fast.exchange(fast) == fast) return;
  rex::chrono::Clock::set_guest_time_scalar(fast ? kFastScale : 1.0);
  REXLOG_INFO("[observer] guest clock x{} (relay tick {}, live {})", fast ? kFastScale : 1.0, g_pushed_n,
              g_live.load(std::memory_order_relaxed));
}

// RequestLeave in the match: one record that drops every QueueManager slot, as if every player
// had disconnected (r8 findings 13 and 15). The peek's drop handler then finds no humans, stops
// the merge and shuts the comm; FeedIdle keeps the sim ticking to the stock end.
bool g_leave_sent = false;
void PushLeave(PPCContext& ctx, uint8_t* base, uint32_t ocuq, const std::vector<uint32_t>& slots) {
  SetFast(false);
  if (g_leave_sent) return;
  uint32_t mask = 0;
  for (uint32_t i : slots) mask |= 1u << i;
  const uint32_t r = g_mem + kMerge;
  std::memset(REX_RAW_ADDR(r), 0, kRecord);
  REX_STORE_U8(r, 0xFC);
  REX_STORE_U8(r + 3, 2);
  REX_STORE_U16(r + 0xA, uint16_t(mask));
  PPCContext c = GuestCall(ctx, base);
  c.r3.u64 = ocuq;
  c.r4.u64 = r;
  sub_8313DA90(c, base);
  if (!(c.r3.u32 & 0xFF)) return;  // full: next time
  g_leave_sent = true;
  REXLOG_INFO("[observer] leaving: every player dropped locally (mask {:#x})", mask);
}

}  // namespace

namespace nhl::observer {

void StopStream() {
  std::lock_guard lock(g_socket_mutex);
  g_gen.fetch_add(1);
  if (g_socket != INVALID_SOCKET) closesocket(g_socket);  // unblocks the thread's recv
  g_socket = INVALID_SOCKET;
}

void StartStream(const std::string& token, const std::string& relay, bool wait) {
  StopStream();
  // The start-up path runs at static init, before this file's queues are built; they are empty then.
  if (!wait) {
    std::lock_guard lock(g_mutex);
    g_frames.clear();
    g_lobby.clear();
    g_snap.clear();
    g_live.store(0);
  }
  g_started = g_over = g_leave_sent = false;  // HYPOTHESIS: called on the thread that runs the feeder (the net pump's)
  std::thread(StreamThread, g_gen.load(), relay, token, wait).detach();
}

void SetSlotMap(const std::array<int32_t, 12>& map) { g_map = map; }

std::vector<uint8_t> NewestSnap() {
  std::lock_guard lock(g_mutex);
  return g_snap;
}

void NormalSpeed() { SetFast(false); }

bool CatchingUp() { return g_fast.load(std::memory_order_relaxed); }

void ResetFeed() {
  g_rules.Reset();
  ResetPair();  // G2: Versus/HUT rules (observer_versus.cpp)
  for (auto& q : g_queue) q.clear();
  g_records = g_frames_done = 0;
  g_pushed_n = 0;
  g_stuck_logged = g_over = false;
  g_started = true;
  JoinReset();
  {
    std::lock_guard lock(g_sync_mutex);
    g_sync.Reset();
    g_mismatches = 0;
  }
  if (!g_mem) {
    g_mem = REX_KERNEL_MEMORY()->SystemHeapAlloc(kMemSize);
    if (!g_mem) Abort("no guest memory for the feeder");
  }
  if (g_mem) std::memset(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(g_mem), 0, kMemSize);
  std::lock_guard lock(g_mutex);
  REXLOG_INFO("[observer] feeder reset at StartMatch, {} frames waiting, live tick {}", g_frames.size(),
              g_live.load(std::memory_order_relaxed));
}

void FeedMerge(PPCContext& ctx, uint8_t* base, uint32_t qm) {
  if (!g_mem) return;
  const uint32_t ocuq = REX_LOAD_U32(kOcuq);
  const uint32_t count = std::min<uint32_t>(REX_LOAD_U32(qm + kQmCount), 12);
  std::vector<uint32_t> slots;
  for (uint32_t i = 0; i < count; ++i)
    if (int32_t(REX_LOAD_U32(qm + kQmSlots + 4 * i)) != -1) slots.push_back(i);
  if (slots.empty() || !ocuq) return;
  if (LeaveRequested()) return PushLeave(ctx, base, ocuq, slots);
  auto shortest = [&] {
    size_t n = SIZE_MAX;
    for (uint32_t i : slots) n = std::min(n, g_queue[i].size());
    return n;
  };

  for (;;) {
    while (shortest() < kDepth && ApplyFrame(ctx, base)) {
    }
    if (shortest() == 0 || QueuedRecords(base, ocuq) >= kMaxAhead) break;

    const uint32_t merged = g_mem + kMerge, a = g_mem + kFoldA, b = g_mem + kOut;
    std::memcpy(REX_RAW_ADDR(merged), g_queue[slots[0]].front().r.data(), kRecord);
    uint32_t mask = 1u << slots[0];
    bool stuck = false;
    for (size_t k = 1; k < slots.size() && !stuck; ++k) {
      std::memcpy(REX_RAW_ADDR(a), REX_RAW_ADDR(merged), kRecord);
      std::memcpy(REX_RAW_ADDR(b), g_queue[slots[k]].front().r.data(), kRecord);
      PPCContext c = GuestCall(ctx, base);
      c.r3.u64 = a;
      c.r4.u64 = b;
      c.r5.u64 = merged;
      sub_831456F0(c, base);
      if (!c.r3.u32) {
        // Overlapping position masks: the stock merge spins on these heads forever.
        if (!g_stuck_logged) REXLOG_ERROR("[observer] records overlap (slot {}): merging stopped", slots[k]);
        g_stuck_logged = stuck = true;
      }
      mask |= 1u << slots[k];
    }
    if (stuck) break;
    REX_STORE_U8(merged + 3, 2);
    // Live join (observer_join.cpp): the pre-game one record at a time, then nothing before X.
    const JoinAct act = JoinGate(base, g_queue[slots[0]].front().n, merged, QueuedRecords(base, ocuq),
                                 g_live.load(std::memory_order_relaxed));
    if (act == JoinAct::kHold) break;
    if (act == JoinAct::kDrop) {
      for (uint32_t i : slots) g_queue[i].pop_front();
      continue;
    }
    PPCContext c = GuestCall(ctx, base);
    c.r3.u64 = ocuq;
    c.r4.u64 = merged;
    sub_8313DA90(c, base);
    if (!(c.r3.u32 & 0xFF)) break;  // full: the same heads go next time
    g_pushed_n = g_queue[slots[0]].front().n;
    if (act == JoinAct::kPushAgain) continue;
    for (uint32_t i : slots) g_queue[i].pop_front();
    if (++g_records % kLogEvery == 0) {
      std::lock_guard lock(g_mutex);
      REXLOG_INFO("[observer] record {}: slots {:#x}, tick {}, {} frames done, {} waiting, live {}", g_records, mask,
                  g_pushed_n, g_frames_done, g_frames.size(), g_live.load(std::memory_order_relaxed));
    }
  }

  // The sim's relay tick: the last pushed one, less what the OCUQ still holds.
  const uint32_t queued = QueuedRecords(base, ocuq);
  const uint32_t sim = g_pushed_n > queued ? g_pushed_n - queued : 0;
  if (g_pushed_n) ReleaseLobby(sim, false);
  NoteBehind(g_live.load(std::memory_order_relaxed) > sim ? g_live.load(std::memory_order_relaxed) - sim : 0);
  SetFast(!g_over && FastForward(g_fast.load(), g_live.load(std::memory_order_relaxed), sim));
}

void FeedIdle(PPCContext& ctx, uint8_t* base) {
  const uint32_t facade = REX_LOAD_U32(kFacade);
  const uint32_t qm = facade ? REX_LOAD_U32(facade + kFacadeQm) : 0;
  const uint32_t ocuq = REX_LOAD_U32(kOcuq);
  if (!g_started || !qm || !ocuq || !g_mem) return;
  const uint32_t state = REX_LOAD_U32(facade + kFacadeState);
  if (state != kMatchOver && !REX_LOAD_U8(qm + kQmStopped)) return;
  if (!g_over) {
    g_over = true;
    std::lock_guard lock(g_mutex);
    REXLOG_INFO("[observer] match over (facade state {}, merge stopped {}) at relay tick {}, {} frames unused: "
                "empty records from here",
                state, REX_LOAD_U8(qm + kQmStopped), g_pushed_n, g_frames.size());
  }
  SetFast(false);
  ReleaseLobby(0, true);  // no more records: the rest (post-game traffic) goes now
  // As the players' sub_83142DF0 does at the switch: the merge stops for good.
  if (state == kMatchOver) REX_STORE_U8(qm + kQmStopped, 1);
  if (REX_LOAD_U32(ocuq + kOcuqFrames) >= kIdleFrames) return;
  const uint32_t r = g_mem + kMerge;
  std::memset(REX_RAW_ADDR(r), 0, kRecord);
  REX_STORE_U8(r, 0xFC);
  REX_STORE_U8(r + 3, 2);
  PPCContext c = GuestCall(ctx, base);
  c.r3.u64 = ocuq;
  c.r4.u64 = r;
  sub_8313DA90(c, base);
}

void NoteOwnSync(uint8_t* base, uint32_t record) {
  if (!On() || !record) return;
  std::lock_guard lock(g_sync_mutex);
  const auto found = g_sync.Own(LoadSync(base, record));
  LogMismatches(found, g_sync.Compared());
}

}  // namespace nhl::observer

// PlaybackUpdate (render task, once per render frame in a match): while the sim catches up,
// the render thread draws a frame every 50 ms at most, leaving the CPU to the sim.
extern "C" REX_FUNC(sub_83367988) {
  if (g_fast.load(std::memory_order_relaxed)) std::this_thread::sleep_for(kThrottle);
  __imp__sub_83367988(ctx, base);
}

