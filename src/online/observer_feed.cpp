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

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "src/online/observer.h"
#include "src/online/observer_modes.h"  // G2

namespace {

using nhl::observer::Contribution;
using nhl::observer::SlotRules;
using nhl::observer::TickFrame;

constexpr uint32_t kOcuq = 0x83C17054;  // u32: the OCUQ
constexpr uint32_t kRecord = 0xFC;      // merged record size
constexpr uint32_t kQmCount = 0x44, kQmSlots = 0x4C;
constexpr uint32_t kMaxWire = 0x200;
constexpr uint32_t kLogEvery = 300;

// Stream thread -> game thread.
std::mutex g_mutex;
std::deque<TickFrame> g_frames;

// Game thread only.
using Record = std::array<uint8_t, kRecord>;
SlotRules g_rules;
std::array<std::deque<Record>, 12> g_queue;
std::array<int32_t, 12> g_map;
// Guest scratch: 12 previous-state records, then decode, unpack, merge and wire buffers.
uint32_t g_mem = 0;
constexpr uint32_t kPrev = 0, kDecode = 12 * 0x100, kOut = kDecode + 0x200, kMerge = kOut + 0x100,
                   kFoldA = kMerge + 0x100, kWire = kFoldA + 0x100, kMemSize = kWire + kMaxWire;
uint64_t g_records = 0, g_frames_done = 0;
uint32_t g_last_n = 0;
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

// Connects and sends the hello until the relay answers OK; then reads frames until EOF.
void StreamThread() {
  std::this_thread::sleep_for(std::chrono::seconds(5));  // started at static init: let logging start
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  const char* target = std::getenv("NHL_OBSERVER_STREAM");
  const char* token = std::getenv("NHL_OBSERVER_TOKEN");
  sockaddr_in relay{}, local{};
  if (!ParseAddress(target, relay) || !token || !*token) {
    REXLOG_ERROR("[observer] NHL_OBSERVER_STREAM (ip:port) and NHL_OBSERVER_TOKEN are needed: no input stream");
    return;
  }
  const char* local_ip = std::getenv("NHL_ONLINE_IP");
  const bool bind_local = local_ip && inet_pton(AF_INET, local_ip, &local.sin_addr) == 1;
  local.sin_family = AF_INET;
  const std::string hello = std::string("RSOBS 1 ") + token + "\n";

  for (;;) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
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
      REXLOG_WARN("[observer] stream {}: {}", target, answer.empty() ? "no answer" : answer);
      closesocket(s);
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
      TickFrame f;
      if (!nhl::observer::ParseTick(buf.data(), len, f)) {
        if (buf[0] == 1) REXLOG_WARN("[observer] malformed TICK frame ({} bytes)", len);
        continue;  // another frame type: v1 has none
      }
      ++frames;
      std::lock_guard lock(g_mutex);
      g_frames.push_back(std::move(f));
    }
    // A reconnect would replay the match from its start, so the stream ends here.
    REXLOG_WARN("[observer] stream closed after {} frames: no more input", frames);
    closesocket(s);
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

void Queue(PPCContext& ctx, uint8_t* base, const Contribution& in) {
  const int32_t g = in.slot < 12 ? g_map[in.slot] : -1;
  if (g < 0 || g >= 12) {
    static bool logged = false;
    if (!logged) REXLOG_WARN("[observer] relay slot {} has no game index: its input is ignored", in.slot);
    logged = true;
    return;
  }
  Record r{};
  if (in.drop) {
    r[3] = 2;
    r[0xA] = uint8_t((1u << g) >> 8);
    r[0xB] = uint8_t(1u << g);
    REXLOG_INFO("[observer] relay slot {} (game index {}) dropped at tick {}", in.slot, g, g_last_n);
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
    c.r3.u64 = g_mem + kDecode;
    c.r4.u64 = g_mem + kPrev + 0x100 * uint32_t(g);
    c.r5.u64 = g_mem + kOut;
    sub_83145230(c, base);
    std::memcpy(r.data(), REX_RAW_ADDR(g_mem + kOut), kRecord);
  }
  g_queue[g].push_back(r);
}

}  // namespace

namespace nhl::observer {

void StartStream() { std::thread(StreamThread).detach(); }

void SetSlotMap(const std::array<int32_t, 12>& map) { g_map = map; }

void ResetFeed() {
  g_rules.Reset();
  ResetPair();  // G2: Versus/HUT rules (observer_versus.cpp)
  for (auto& q : g_queue) q.clear();
  g_records = g_frames_done = 0;
  g_stuck_logged = false;
  if (!g_mem) {
    g_mem = REX_KERNEL_MEMORY()->SystemHeapAlloc(kMemSize);
    if (!g_mem) Abort("no guest memory for the feeder");
  }
  if (g_mem) std::memset(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(g_mem), 0, kMemSize);
  std::lock_guard lock(g_mutex);
  REXLOG_INFO("[observer] feeder reset at StartMatch, {} frames waiting", g_frames.size());
}

void FeedMerge(PPCContext& ctx, uint8_t* base, uint32_t qm) {
  if (!g_mem) return;
  std::deque<TickFrame> frames;
  {
    std::lock_guard lock(g_mutex);
    frames.swap(g_frames);
  }
  const bool pair = PairComm(base);  // G2: Versus/HUT take the 2-player comm's rules
  for (const TickFrame& f : frames) {
    g_last_n = f.n;
    ++g_frames_done;
    for (const Contribution& c : pair ? ApplyPair(f) : g_rules.Apply(f)) Queue(ctx, base, c);
  }

  const uint32_t ocuq = REX_LOAD_U32(kOcuq);
  const uint32_t count = std::min<uint32_t>(REX_LOAD_U32(qm + kQmCount), 12);
  for (;;) {
    std::vector<uint32_t> slots;
    for (uint32_t i = 0; i < count; ++i)
      if (int32_t(REX_LOAD_U32(qm + kQmSlots + 4 * i)) != -1) slots.push_back(i);
    if (slots.empty() || !ocuq) return;
    for (uint32_t i : slots)
      if (g_queue[i].empty()) return;

    const uint32_t merged = g_mem + kMerge, a = g_mem + kFoldA, b = g_mem + kOut;
    std::memcpy(REX_RAW_ADDR(merged), g_queue[slots[0]].front().data(), kRecord);
    uint32_t mask = 1u << slots[0];
    for (size_t k = 1; k < slots.size(); ++k) {
      std::memcpy(REX_RAW_ADDR(a), REX_RAW_ADDR(merged), kRecord);
      std::memcpy(REX_RAW_ADDR(b), g_queue[slots[k]].front().data(), kRecord);
      PPCContext c = GuestCall(ctx, base);
      c.r3.u64 = a;
      c.r4.u64 = b;
      c.r5.u64 = merged;
      sub_831456F0(c, base);
      if (!c.r3.u32) {
        // Overlapping position masks: the stock merge spins on these heads forever.
        if (!g_stuck_logged) REXLOG_ERROR("[observer] records overlap (slot {}): merging stopped", slots[k]);
        g_stuck_logged = true;
        return;
      }
      mask |= 1u << slots[k];
    }
    REX_STORE_U8(merged + 3, 2);
    PPCContext c = GuestCall(ctx, base);
    c.r3.u64 = ocuq;
    c.r4.u64 = merged;
    sub_8313DA90(c, base);
    if (!(c.r3.u32 & 0xFF)) return;  // full: the same heads go next time
    for (uint32_t i : slots) g_queue[i].pop_front();
    if (++g_records % kLogEvery == 0) {
      std::lock_guard lock(g_mutex);
      REXLOG_INFO("[observer] record {}: slots {:#x}, tick {}, {} frames done, {} waiting", g_records, mask, g_last_n,
                  g_frames_done, g_frames.size());
    }
  }
}

}  // namespace nhl::observer
