// Faceoff checkpoint capture (documentation/online/spectating-live-join.md sections 1 and 4).
//
// At every faceoff restore a player's copy takes the checkpoint it is about to load (C1,
// online/client/spectating/c1.h), X being its record index (probe.cpp's) at FACEOFF enter. Players' C1s for
// the same X held the same archive (run c1-a, kickoff), so one copy's C1 is the match's.
// - In a relay game (Blaze's RSREL): it goes to the relay's observer port over TCP, on its own
//   thread, for the relay's spectators (ObserverStream.cs SNAP).
// - NHL_C1_DIR=<dir>: also written to <dir>\c1_<X>_s<slot>.bin.
// A spectator never captures.
//
// Faceoff agreement (NHL_C1_AGREE=0 turns it off): in a relay game the copy sends its checkpoint
// before the restore and waits (at most kAgreeWaitMs) for the relay's answer, the first
// checkpoint for the same faceoff ordinal. Local X counters and input-header sequences
// can differ after presentations; they remain replay metadata, not agreement keys.
// The copy loads that archive instead of its own when they
// differ. Why (prod 2026-11-11, 0.24.1): in 6 of ~27 Team Play games two copies loaded a
// different archive at the opening faceoff (the relay's CheckpointCompare: "archive" differed on
// exactly the copies that later went out of step, never in a clean game), so those copies played
// their own game. The stored milestone can be patched in place during the stoppage at per-copy
// timing (documentation/archive/netcode-research/f1-f2-d10-faceoff.md claim 10; the likely one is the CPU coach,
// gated on AD+0xA8, which advances with each copy's script timing). In a clean game every copy's archive is
// identical, so loading the first one changes nothing there; where they differ, every copy now
// restores the same state. An older relay answers "OK": the copy keeps its own.
//
// Capture point: the restore sub_83426430(mgr) calls sub_8341C8C8(mgr, archive) at 0x834264A8,
// after its archive swap, so r4 there is exactly the archive about to be read. An archive is
// +4 the buffer and +8 the cursor, which a take or a read leaves at the end: used = +8 - +4.

#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "online/client/spectating/c1.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <fmt/format.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/spectating/observer.h"
#include "online/client/network/online.h"
#include "online/client/diagnostics/probe.h"

REX_EXTERN(__imp__sub_8331E8A8);
REX_EXTERN(__imp__sub_8341C8C8);
REX_EXTERN(__imp__sub_833DEAE0);

namespace {

constexpr uint32_t kRestoreCallReturn = 0x834264AC;  // sub_83426430's call of sub_8341C8C8
constexpr uint32_t kArchiveCapacity = 0x55F0;
constexpr uint32_t kSitcom = 0x83C1D220;             // SitcomData: +0x00..+0x47 (+0x48 is a pointer)
constexpr uint32_t kTeamSides = 0x83C1D26C;          // two team pointers: +0x148 the line-path byte
constexpr uint32_t kFightMachine = 0x83C716D4;       // u32 -> 16 bytes
constexpr uint32_t kSyncCounterBase = 0x83C19FD8;    // u32 -> +0x3C0C, +0x3C0D
constexpr uint32_t kLocalSlot = 0x83D18BF1;          // u8
constexpr uint32_t kInputSystem = 0x83D18BE8;        // u32: NHLInputSystem
constexpr uint32_t kOcuq = 0x83C17054;               // u32: the OCUQ
constexpr uint32_t kAD = 0x83C87508;                 // game state; faceoff phase at +0x48
constexpr uint32_t kObjects = 0x83C1D318;            // u32[40]: player objects
constexpr uint32_t kPuck = 0x83C1D274;               // u32: puck object
constexpr uint32_t kTeamStrategy = 0x83C1D26C;       // u32[2]: TeamStrategy pointers
constexpr uint32_t kTrajectoryOffset = 32;           // object -> body; trajectory at body+0x30
constexpr uint32_t kTrajectoryBytes = 64;            // position/velocity/acceleration vectors

constexpr int kAgreeWaitMs = 1500;
// The relay's answer counts only from the same faceoff: same ordinal and X within this many
// records (60 s). The ordinal (SitcomData+0x44) starts over every period; copies take one
// faceoff within a few dozen records of each other. Keyed by the ordinal alone (0.31.5,
// 0.31.6), the first faceoff after each intermission loaded the 1st period's opening
// checkpoint on every copy: period, score and clock back to the start (prod 2026-11-27).
constexpr uint32_t kAgreeMaxApart = 1800;

// Faceoff agreement, on unless NHL_C1_AGREE=0.
const bool g_agree = [] {
  const char* v = std::getenv("NHL_C1_AGREE");
  return !(v && v[0] == '0');
}();

const std::string g_dir = [] {
  const char* v = std::getenv("NHL_C1_DIR");
  return std::string(v ? v : "");
}();

// Sim thread. The last skip check's inputs, and X's (copied at FACEOFF enter, X's A tick).
struct Entry {
  uint32_t counter = 0;
  std::array<uint8_t, 96> staged{};
};
Entry g_last, g_at_x;
uint32_t g_x = 0, g_seq_x = 0;

bool Capturing() { return (!g_dir.empty() || nhl::observer::RelayPort()) && !nhl::observer::On(); }

// One checkpoint to the relay's observer port, at the address this copy's game reaches the relay
// on (XNetServerToInAddr: the Blaze server's), from the address it plays from (the relay takes
// checkpoints from players' addresses only). Its own thread; 5 s limits; never retried.
void SendToRelay(uint16_t port, std::vector<uint8_t> body, uint32_t x) {
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  const DWORD timeout_ms = 5000;
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof timeout_ms);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof timeout_ms);
  sockaddr_in relay{}, local{};
  relay.sin_family = local.sin_family = AF_INET;
  relay.sin_port = htons(port);
  relay.sin_addr.s_addr = nhl::online::ServerAddr();
  const char* local_ip = std::getenv("NHL_ONLINE_IP");
  const bool bind_local = local_ip && inet_pton(AF_INET, local_ip, &local.sin_addr) == 1;
  std::string head = "RSC1 1\n";
  for (int i = 0; i < 4; ++i) head += char(uint8_t(body.size() >> (8 * i)));
  auto send_all = [&](const char* p, size_t n) {
    for (int k; n; p += k, n -= size_t(k))
      if ((k = send(s, p, int(n), 0)) <= 0) return false;
    return true;
  };
  std::string answer;
  if ((!bind_local || bind(s, reinterpret_cast<sockaddr*>(&local), sizeof local) == 0) &&
      connect(s, reinterpret_cast<sockaddr*>(&relay), sizeof relay) == 0 && send_all(head.data(), head.size()) &&
      send_all(reinterpret_cast<const char*>(body.data()), body.size())) {
    char c;
    while (answer.size() < 64 && recv(s, &c, 1, 0) == 1 && c != '\n') answer += c;
  }
  closesocket(s);
  WSACleanup();
  if (answer == "OK")
    REXLOG_INFO("[c1] checkpoint X {} sent to the relay ({} bytes)", x, body.size());
  else
    REXLOG_WARN("[c1] checkpoint X {} not taken by the relay (port {}): {}", x, port,
                answer.empty() ? "no answer" : answer);
}

// A TCP connection to the relay's observer port for the agreement, with its options set, from
// the address this copy plays from. INVALID_SOCKET when it cannot connect. Holds a WSAStartup
// reference that CloseRelay gives back.
SOCKET ConnectRelay(uint16_t port) {
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return INVALID_SOCKET;
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return WSACleanup(), INVALID_SOCKET;
  const DWORD timeout_ms = kAgreeWaitMs;
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof timeout_ms);
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof timeout_ms);
  const BOOL nodelay = TRUE;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof nodelay);
  sockaddr_in relay{}, local{};
  relay.sin_family = local.sin_family = AF_INET;
  relay.sin_port = htons(port);
  relay.sin_addr.s_addr = nhl::online::ServerAddr();
  const char* local_ip = std::getenv("NHL_ONLINE_IP");
  const bool bind_local = local_ip && inet_pton(AF_INET, local_ip, &local.sin_addr) == 1;
  if ((bind_local && bind(s, reinterpret_cast<sockaddr*>(&local), sizeof local) != 0) ||
      connect(s, reinterpret_cast<sockaddr*>(&relay), sizeof relay) != 0) {
    closesocket(s);
    WSACleanup();
    return INVALID_SOCKET;
  }
  return s;
}

void CloseRelay(SOCKET s) {
  if (s == INVALID_SOCKET) return;
  closesocket(s);
  WSACleanup();
}

// The agreement's connection, opened at FACEOFF enter (X's A tick) on its own thread so the
// restore a few records later does not wait for the TCP handshake (one round trip of the ~4 the
// exchange used to take: issue #367). The relay waits HelloTimeoutMs (5 s) for the hello, far
// more than X to R. Sim thread owns g_pre; the connecting thread fills the shared state.
struct PreConnect {
  std::mutex m;
  std::condition_variable cv;
  bool done = false, abandoned = false;
  SOCKET s = INVALID_SOCKET;
};
std::shared_ptr<PreConnect> g_pre;
uint16_t g_pre_port = 0;

void AbandonPreConnect() {
  if (!g_pre) return;
  std::lock_guard lock(g_pre->m);
  if (g_pre->done) CloseRelay(std::exchange(g_pre->s, INVALID_SOCKET));
  g_pre->abandoned = true;  // a connect still under way closes its own socket
  g_pre.reset();
}

void StartPreConnect(uint16_t port) {
  AbandonPreConnect();
  auto pre = std::make_shared<PreConnect>();
  g_pre = pre;
  g_pre_port = port;
  std::thread([pre, port] {
    const SOCKET s = ConnectRelay(port);
    std::lock_guard lock(pre->m);
    if (pre->abandoned) return CloseRelay(s);
    pre->s = s;
    pre->done = true;
    pre->cv.notify_all();
  }).detach();
}

// The pre-opened connection for `port`, waiting for its connect at most `wait`; INVALID_SOCKET
// when there is none (the caller connects itself).
SOCKET TakePreConnect(uint16_t port, std::chrono::milliseconds wait) {
  if (!g_pre || g_pre_port != port) return AbandonPreConnect(), INVALID_SOCKET;
  auto pre = std::move(g_pre);
  std::unique_lock lock(pre->m);
  if (!pre->cv.wait_for(lock, wait, [&] { return pre->done; })) {
    pre->abandoned = true;
    return INVALID_SOCKET;
  }
  return std::exchange(pre->s, INVALID_SOCKET);
}

// The agreement exchange: "RSC1 2\n", u32 length, the checkpoint; the relay answers
// "C1 <length>\n" and the faceoff's agreed checkpoint, "SAME" when that is what this copy loads
// already (take tick, archive, scales), or "OK" when it predates this.
// Synchronous, on the sim thread, kAgreeWaitMs at most. Empty when there is no answer to use.
std::vector<uint8_t> AgreeWithRelay(uint16_t port, const std::vector<uint8_t>& body, uint32_t x) {
  std::vector<uint8_t> answer;
  std::string head = "RSC1 2\n";
  for (int i = 0; i < 4; ++i) head += char(uint8_t(body.size() >> (8 * i)));
  std::string line;
  // One exchange on `s` (closed after): fills `line` and, for "C1", `answer`.
  auto exchange = [&](SOCKET s) {
    if (s == INVALID_SOCKET) return;
    auto send_all = [&](const char* p, size_t n) {
      for (int k; n; p += k, n -= size_t(k))
        if ((k = send(s, p, int(n), 0)) <= 0) return false;
      return true;
    };
    if (send_all(head.data(), head.size()) && send_all(reinterpret_cast<const char*>(body.data()), body.size())) {
      char c;
      while (line.size() < 64 && recv(s, &c, 1, 0) == 1 && c != '\n') line += c;
      if (line.rfind("C1 ", 0) == 0) {
        const long n = std::strtol(line.c_str() + 3, nullptr, 10);
        if (n > 0 && n <= 64 * 1024) {
          answer.resize(size_t(n));
          size_t got = 0;
          for (int k; got < answer.size() && (k = recv(s, reinterpret_cast<char*>(answer.data() + got),
                                                        int(answer.size() - got), 0)) > 0;)
            got += size_t(k);
          if (got != answer.size()) answer.clear();
        }
      }
    }
    CloseRelay(s);
  };
  const auto start = std::chrono::steady_clock::now();
  const auto half = std::chrono::milliseconds(kAgreeWaitMs / 2);
  const char* how = "pre-opened";
  SOCKET s = TakePreConnect(port, half);
  if (s == INVALID_SOCKET) {
    how = "new";
    s = ConnectRelay(port);
  }
  exchange(s);
  // A pre-opened connection the relay had already given up on: once more on a new one, time allowing.
  if (line.empty() && how[0] == 'p' && std::chrono::steady_clock::now() - start < half) {
    how = "reopened";
    exchange(ConnectRelay(port));
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  if (line == "SAME")
    REXLOG_INFO("[c1] checkpoint X {}: relay answered in {} ms ({} connection): same as ours", x, ms, how);
  else if (answer.empty())
    REXLOG_WARN("[c1] checkpoint X {}: no agreement from the relay (port {}, {} ms): {}", x, port, ms,
                line.empty() ? "no answer" : line);
  else
    REXLOG_INFO("[c1] checkpoint X {}: relay answered in {} ms ({} connection)", x, ms, how);
  return answer;
}

uint64_t Fnv(const uint8_t* p, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

// A valid address range is not enough: an allocated guest page can still be unmapped in the
// host view. Match the guarded diagnostic reads used by shared/diagnostics/guest_read.h before using REX_LOAD.
bool GuestReadable(uint8_t* base, uint32_t address, size_t size) {
  if (!address || address < 0x40000000u || uint64_t(address) + size > 0xFFFF0000ull) return false;
  MEMORY_BASIC_INFORMATION mbi{};
  const auto* host = base + address + REX_PHYS_HOST_OFFSET(address);
  if (!VirtualQuery(host, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
      (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
  return reinterpret_cast<uintptr_t>(host) + size <= reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
}

bool ReadU32(uint8_t* base, uint32_t address, uint32_t& value) {
  if (!GuestReadable(base, address, 4)) return false;
  value = REX_LOAD_U32(address);
  return true;
}

uint32_t ObjectIndex(uint8_t* base, uint32_t object) {
  for (uint32_t i = 0; i < 40; ++i) {
    uint32_t candidate = 0;
    if (ReadU32(base, kObjects + 4 * i, candidate) && candidate == object) return i;
  }
  return UINT32_MAX;
}

void LogFaceoffState(uint8_t* base, uint32_t stream_index) {
  // FNV-1a over each valid puck/object trajectory in table order. Guest bytes stay big-endian.
  std::array<uint8_t, 41 * kTrajectoryBytes> trajectories{};
  size_t trajectory_size = 0;
  uint32_t skipped = 0;
  for (uint32_t i = 0; i < 41; ++i) {
    uint32_t object = 0;
    const uint32_t slot = i == 0 ? kPuck : kObjects + 4 * (i - 1);
    uint32_t body = 0;
    if (!ReadU32(base, slot, object) || !GuestReadable(base, object, 4) ||
        !ReadU32(base, object + kTrajectoryOffset, body) ||
        !GuestReadable(base, body + 0x30, kTrajectoryBytes)) {
      ++skipped;
      continue;
    }
    std::memcpy(trajectories.data() + trajectory_size, REX_RAW_ADDR(body + 0x30), kTrajectoryBytes);
    trajectory_size += kTrajectoryBytes;
  }
  REXLOG_INFO("[faceoff-state] kind=hash R={} fnv1a={:016x} trajectories={} skipped={}", stream_index,
              Fnv(trajectories.data(), trajectory_size), trajectory_size / kTrajectoryBytes, skipped);

  for (uint32_t team = 0; team < 2; ++team) {
    uint32_t ts = 0;
    if (!ReadU32(base, kTeamStrategy + team * 4, ts) || !GuestReadable(base, ts + 0x1A8, 28)) {
      REXLOG_INFO("[faceoff-state] kind=team R={} team={} unavailable", stream_index, team);
      continue;
    }
    std::string line = fmt::format("[faceoff-state] kind=team R={} team={} entries=", stream_index, team);
    for (uint32_t position = 0; position < 7; ++position) {
      uint32_t player = 0;
      if (!ReadU32(base, ts + 0x1A8 + position * 4, player) || !GuestReadable(base, player, 0x200)) {
        line += fmt::format("{}:invalid;", position);
        continue;
      }
      uint32_t body = 0, slot_index = 0, slot_pointer = 0;
      ReadU32(base, player + kTrajectoryOffset, body);
      const uint32_t object_index = ObjectIndex(base, player);
      const bool pos_ok = GuestReadable(base, body + 0x30, 28);
      const uint32_t xbits = pos_ok ? REX_LOAD_U32(body + 0x30) : 0;
      const uint32_t zbits = pos_ok ? REX_LOAD_U32(body + 0x38) : 0;
      float x = 0, z = 0;
      std::memcpy(&x, &xbits, sizeof(x));
      std::memcpy(&z, &zbits, sizeof(z));
      ReadU32(base, player + 0x1F8, slot_index);
      ReadU32(base, player + 0x1FC, slot_pointer);
      // Docs establish these as slot index/cached slot pointer, but not the current human owner;
      // retain both raw words so copies can be compared without claiming a controller mapping.
      line += object_index == UINT32_MAX
                  ? fmt::format("{}:addr={:08X},x={:.3f}/{:08X},z={:.3f}/{:08X},slot={:08X}/{:08X};",
                                position, player, x, xbits, z, zbits, slot_index, slot_pointer)
                  : fmt::format("{}:obj={},x={:.3f}/{:08X},z={:.3f}/{:08X},slot={:08X}/{:08X};",
                                position, object_index, x, xbits, z, zbits, slot_index, slot_pointer);
    }
    REXLOG_INFO("{}", line);
  }
}

template <size_t N>
void Copy(std::array<uint8_t, N>& out, uint8_t* base, uint32_t addr) {
  if (addr) std::memcpy(out.data(), REX_RAW_ADDR(addr), N);
}

void Put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}

template <size_t N>
void PutBytes(std::vector<uint8_t>& out, const std::array<uint8_t, N>& a) {
  out.insert(out.end(), a.begin(), a.end());
}

struct Reader {
  const std::vector<uint8_t>& d;
  size_t at = 0;
  bool ok = true;
  uint32_t U32() {
    if (at + 4 > d.size()) return ok = false, 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= uint32_t(d[at + i]) << (8 * i);
    at += 4;
    return v;
  }
  template <size_t N>
  void Bytes(std::array<uint8_t, N>& out) {
    if (at + N > d.size()) return void(ok = false);
    std::memcpy(out.data(), d.data() + at, N);
    at += N;
  }
};

constexpr char kScalesTag[4] = {'H', 'G', 'T', '1'};

// Rig only (NHL_TEST_FACEOFF_HEIGHT=<object>:<scale>[@<profile name>]): this copy (the one signed in
// as that NHL_PROFILE_NAME, or every copy) takes that object's height as giving that scale, as the
// copies of prod games 6245 and 6247 disagreed on one human's height.
struct HeightSkew {
  uint32_t object = 40;
  float scale = 0;
};
const HeightSkew g_height_skew = [] {
  HeightSkew h;
  const char* v = std::getenv("NHL_TEST_FACEOFF_HEIGHT");
  if (!v) return h;
  const std::string s = v;
  const size_t at = s.find('@'), colon = s.find(':');
  const char* me = std::getenv("NHL_PROFILE_NAME");
  if (colon == std::string::npos || (at != std::string::npos && (!me || s.substr(at + 1) != me))) return h;
  h.object = uint32_t(std::strtoul(s.c_str(), nullptr, 10));
  h.scale = float(std::atof(s.substr(colon + 1, at - colon - 1).c_str()));
  return h;
}();

// A skater's (not a goalie's) faceoff-placement scale from his height (his vtable +92, then
// sub_8330BB80: inches clamped 67-81 / 73), as float bits; false for anything else.
bool HeightScale(PPCContext& ctx, uint8_t* base, uint32_t player, uint32_t object, uint32_t& bits) {
  if (!GuestReadable(base, player, 0xB4) || REX_LOAD_U32(player + 40) == 1) return false;
  const uint32_t scale = REX_LOAD_U32(player + 0xB0);
  const uint32_t vtable = REX_LOAD_U32(player);
  if (!GuestReadable(base, scale + 0x1C, 4) || !GuestReadable(base, vtable + 92, 4)) return false;
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 128);
  c.r3.u64 = player;
  {
    PPCContext& ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(vtable + 92));  // the height
  }
  sub_8330BB80(c, base);
  float want = float(c.f1.f64);
  if (object == g_height_skew.object && g_height_skew.scale > 0) want = g_height_skew.scale;
  std::memcpy(&bits, &want, 4);
  return true;
}

// The scales the relay's first checkpoint carried for the faceoff being restored, by object index
// (0: none). Set at each restore, read by the placement (CanonicalScales). Sim thread.
std::array<uint32_t, 40> g_agreed_scales{};

}  // namespace

namespace nhl::c1 {

bool SkaterHeightScale(PPCContext& ctx, uint8_t* base, uint32_t object, uint32_t& bits) {
  uint32_t player = 0;
  return object < 40 && ReadU32(base, kObjects + 4 * object, player) && HeightScale(ctx, base, player, object, bits);
}

// "RSC1", version 2, then the fields in Checkpoint's order (u32 little-endian; the archive and
// the controllers with a count in front).
std::vector<uint8_t> Serialize(const Checkpoint& c) {
  std::vector<uint8_t> out = {'R', 'S', 'C', '1'};
  Put32(out, 2);
  for (uint32_t v : {c.x, c.r, c.take_tick, c.ordinal, c.seq_x, c.skip_counter}) Put32(out, v);
  PutBytes(out, c.staged);
  Put32(out, uint32_t(c.archive.size()));
  out.insert(out.end(), c.archive.begin(), c.archive.end());
  PutBytes(out, c.sitcom);
  PutBytes(out, c.line);
  PutBytes(out, c.fight);
  PutBytes(out, c.sync_counter);
  Put32(out, uint32_t(c.controllers.size()));
  for (const Controller& k : c.controllers) {
    Put32(out, k.code);
    PutBytes(out, k.bytes);
  }
  out.insert(out.end(), kScalesTag, kScalesTag + 4);
  Put32(out, uint32_t(c.scales.size()));
  for (const auto& [object, bits] : c.scales) {
    Put32(out, object);
    Put32(out, bits);
  }
  return out;
}

std::optional<Checkpoint> Parse(const std::vector<uint8_t>& bytes) {
  if (bytes.size() < 8 || std::memcmp(bytes.data(), "RSC1", 4) != 0) return std::nullopt;
  Reader r{bytes, 4};
  if (r.U32() != 2) return std::nullopt;
  Checkpoint c;
  c.x = r.U32(), c.r = r.U32(), c.take_tick = r.U32(), c.ordinal = r.U32(), c.seq_x = r.U32();
  c.skip_counter = r.U32();
  r.Bytes(c.staged);
  const uint32_t used = r.U32();
  if (!r.ok || used > kArchiveCapacity || r.at + used > bytes.size()) return std::nullopt;
  c.archive.assign(bytes.begin() + r.at, bytes.begin() + r.at + used);
  r.at += used;
  r.Bytes(c.sitcom);
  r.Bytes(c.line);
  r.Bytes(c.fight);
  r.Bytes(c.sync_counter);
  const uint32_t n = r.U32();
  for (uint32_t i = 0; r.ok && i < n && i < 64; ++i) {
    Controller k;
    k.code = r.U32();
    r.Bytes(k.bytes);
    c.controllers.push_back(k);
  }
  if (!r.ok) return std::nullopt;
  if (r.at + 8 <= bytes.size() && std::memcmp(bytes.data() + r.at, kScalesTag, 4) == 0) {
    r.at += 4;
    const uint32_t count = r.U32();
    for (uint32_t i = 0; r.ok && i < count && i < 40; ++i) {
      const uint32_t object = r.U32(), bits = r.U32();
      if (r.ok && object < 40) c.scales.emplace_back(object, bits);
    }
    if (!r.ok) c.scales.clear();
  }
  return c;
}

void OnSkipCheck(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  if (nhl::observer::JoinApplyXEntry(base, object) || !Capturing()) return;
  g_last.counter = REX_LOAD_U32(object + 0x1C);
  const uint32_t input = REX_LOAD_U32(kInputSystem);
  if (input) Copy(g_last.staged, base, input + 0x14);
}

// NHL_PROBE_SKIP_TRACE=1 (rig only): one line per sim frame from the first STORYTELLER / PRE_FACEOFF / SYNCHING
// of the process for kSkipTraceFrames frames, covering SYNCHING, the faceoff restore and
// kickoff. Per frame: the skip check's result and counter (sub_828A0360: counts while every
// valid staged slot shows 0x200, skips counts 5 and 6), the stream index, game time AD+0xA8,
// SITCOM state, the next queued record's sequence byte and the staged valid / 0x200 / 0x10
// masks. Copies of one match are lined up by game time and sequence byte to find the first
// frame whose skip decision or masks differ. Read-only; bounded; off by default.
void AfterSkipCheck(PPCContext& ctx, uint32_t object, uint8_t* base) {
  static const bool on = [] {
    const char* v = std::getenv("NHL_PROBE_SKIP_TRACE");
    return v && *v && *v != '0';
  }();
  constexpr uint32_t kSkipTraceFrames = 12000;
  static uint32_t frames = 0;
  static bool started = false;
  if (!on || frames >= kSkipTraceFrames || nhl::observer::On()) return;
  const uint32_t state = REX_LOAD_U32(kSitcom);
  if (!started) {
    if (state != 10 && state != 1 && state != 2) return;  // from the first STORYTELLER / PRE_FACEOFF
    started = true;
  }
  ++frames;
  const uint32_t input = REX_LOAD_U32(kInputSystem);
  uint32_t valid = 0, m200 = 0, m10 = 0;
  for (uint32_t i = 0; input && i < 12; ++i) {
    const uint32_t entry = input + 0x14 + 8 * i;
    if (!REX_LOAD_U8(entry + 4)) continue;
    valid |= 1u << i;
    const uint32_t flags = REX_LOAD_U32(entry);
    if (flags & 0x200) m200 |= 1u << i;
    if (flags & 0x10) m10 |= 1u << i;
  }
  int seq = -1;
  const uint32_t ocuq = REX_LOAD_U32(kOcuq);
  const uint32_t inner = ocuq ? REX_LOAD_U32(ocuq + 0xC) : 0;
  if (inner) {
    const uint32_t read = REX_LOAD_U32(REX_LOAD_U32(inner + 8));
    if (read != REX_LOAD_U32(inner + 0x18)) seq = REX_LOAD_U8(REX_LOAD_U32(inner + 4) + read * 0xFC + 2);
  }
  // used: byte 2 of the record the last OCUQ pop read (the one this frame consumes when the
  // pop precedes the check); keying copies on it, not on `seq` (next unread, arrival-dependent).
  const auto pop = nhl::probe::LastPopped();
  // Each stream index's record once, whole (rig only), to see which bytes differ by copy.
  // Only when the contents change (idle stretches repeat one record), and not in live play.
  static uint32_t rec_idx = ~0u;
  static uint64_t rec_hash = 0;
  if (nhl::probe::StreamIndex() != rec_idx && pop.hash != rec_hash && state != 4) {
    rec_idx = nhl::probe::StreamIndex();
    rec_hash = pop.hash;
    std::string hex;
    hex.reserve(0xFC * 2);
    for (uint32_t i = 0; i < 0xFC; ++i) hex += fmt::format("{:02x}", pop.bytes[i]);
    REXLOG_INFO("[skip-rec] idx={} {}", rec_idx, hex);
  }
  REXLOG_INFO("[skip-trace] f={} idx={} gt={} sitcom={} skip={} counter={} seq={} valid={:03X} m200={:03X} "
              "m10={:03X} used={} pops={} sub={} h={:016x}",
              frames, nhl::probe::StreamIndex(), REX_LOAD_U32(kAD + 0xA8), state, ctx.r3.u32 & 0xFF,
              REX_LOAD_U32(object + 0x1C), seq, valid, m200, m10, pop.seq, pop.pops,
              REX_LOAD_U32(0x83BFE998) ? int(REX_LOAD_U32(REX_LOAD_U32(0x83BFE998) + 0x2C)) : -1, pop.hash);
}

}  // namespace nhl::c1

// FACEOFF enter (on X's A tick): X's record index, sequence byte and first-frame inputs.
extern "C" REX_FUNC(sub_8331E8A8) {
  {
    static uint32_t logged_gd = 0;  // each match's first faceoff: the lineups it plays with
    const uint32_t gd = REX_LOAD_U32(0x83BFE99C);
    if (gd && gd != logged_gd) nhl::online::LogLineup(base, "first faceoff");
    logged_gd = gd;
  }
  if (Capturing()) {
    g_x = nhl::probe::StreamIndex();
    g_at_x = g_last;
    g_seq_x = 0;
    const uint32_t ocuq = REX_LOAD_U32(kOcuq);
    const uint32_t inner = ocuq ? REX_LOAD_U32(ocuq + 0xC) : 0;
    if (inner) {
      const uint32_t read = REX_LOAD_U32(REX_LOAD_U32(inner + 8));
      if (read != REX_LOAD_U32(inner + 0x18)) g_seq_x = REX_LOAD_U8(REX_LOAD_U32(inner + 4) + read * 0xFC + 2);
    }
    if (const uint16_t port = nhl::observer::RelayPort(); port && g_agree) StartPreConnect(port);
  }
  __imp__sub_8331E8A8(ctx, base);
}

// The restore's load (r3 mgr, r4 archive): capture first.
extern "C" REX_FUNC(sub_8341C8C8) {
  if (!Capturing() || uint32_t(ctx.lr) != kRestoreCallReturn) return __imp__sub_8341C8C8(ctx, base);
  const uint32_t mgr = ctx.r3.u32, archive = ctx.r4.u32;
  const uint32_t buffer = REX_LOAD_U32(archive + 4);
  uint32_t used = REX_LOAD_U32(archive + 8) - buffer;
  if (used > kArchiveCapacity) used = kArchiveCapacity;

  // Rig only (NHL_C1_TEST_SKEW=<offset>[:<mask>], hex, mask 1 by default): at the first faceoff
  // this copy XORs that archive byte and sends 400 ms late, so its archive differs from the first
  // copy's, as two copies' did in prod. 2026-11-12, two copies, +13A3:01 (the gameplay LCG,
  // AD+0xAC; prod game 3009's split differed there): agreement off, the copies parted at the
  // restore (1962 of ~2000 digests differ); on, the skewed copy loaded the first's, 0 differ.
  static long skew_mask = 1;
  static const long skew_at = [] {
    const char* v = std::getenv("NHL_C1_TEST_SKEW");
    if (!v) return -1L;
    char* end = nullptr;
    const long at = std::strtol(v, &end, 16);
    if (end && *end == ':') skew_mask = std::strtol(end + 1, nullptr, 16);
    return at;
  }();
  static bool skewed = false;
  if (skew_at >= 0 && !skewed && uint32_t(skew_at) < used) {
    skewed = true;
    REX_STORE_U8(buffer + uint32_t(skew_at), uint8_t(REX_LOAD_U8(buffer + uint32_t(skew_at)) ^ uint8_t(skew_mask)));
    REXLOG_WARN("[c1] test skew: archive byte +{:X} flipped at X {}", skew_at, g_x);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
  }

  nhl::c1::Checkpoint c;
  c.x = g_x;
  c.r = nhl::probe::StreamIndex();
  c.take_tick = REX_LOAD_U32(mgr + 0xC);
  c.ordinal = REX_LOAD_U32(kSitcom + 0x44);
  c.seq_x = g_seq_x;
  c.skip_counter = g_at_x.counter;
  c.staged = g_at_x.staged;
  c.archive.assign(REX_RAW_ADDR(buffer), REX_RAW_ADDR(buffer) + used);
  Copy(c.sitcom, base, kSitcom);
  for (uint32_t t = 0; t < 2; ++t)
    if (const uint32_t team = REX_LOAD_U32(kTeamSides + 4 * t)) c.line[t] = REX_LOAD_U8(team + 0x148);
  Copy(c.fight, base, REX_LOAD_U32(kFightMachine));
  if (const uint32_t counter = REX_LOAD_U32(kSyncCounterBase)) Copy(c.sync_counter, base, counter + 0x3C0C);
  const uint32_t input = REX_LOAD_U32(kInputSystem);
  for (uint32_t node = input ? REX_LOAD_U32(input) : 0, n = 0; node && n < 64; node = REX_LOAD_U32(node + 4), ++n) {
    nhl::c1::Controller k;
    k.code = REX_LOAD_U32(node + 0x54);
    Copy(k.bytes, base, node + 0x10);
    c.controllers.push_back(k);
  }
  g_agreed_scales = {};
  std::string heights;
  for (uint32_t i = 0; i < 40; ++i) {
    uint32_t player = 0, bits = 0;
    if (!ReadU32(base, kObjects + 4 * i, player) || !HeightScale(ctx, base, player, i, bits)) continue;
    c.scales.emplace_back(i, bits);
    float scale = 0;
    std::memcpy(&scale, &bits, 4);
    heights += fmt::format(" {}:{:.4f}", i, scale);
  }
  REXLOG_INFO("[faceoff-state] kind=height X={} scales from height:{}", c.x, heights);

  const uint32_t slot = REX_LOAD_U8(kLocalSlot);
  REXLOG_INFO("[c1] captured: X {} (seq {}) R {} slot {} ordinal {} take tick {} skip counter {} archive {} bytes "
              "hash {:016x}, {} controllers",
              c.x, c.seq_x, c.r, slot, c.ordinal, c.take_tick, c.skip_counter, used, Fnv(c.archive.data(), used),
              c.controllers.size());
  std::vector<uint8_t> out = nhl::c1::Serialize(c);
  const uint16_t relay_port = nhl::observer::RelayPort();
  const char* loaded_source = "own";
  if (relay_port) {
    if (!g_agree) {
      std::thread(SendToRelay, relay_port, out, c.x).detach();
    } else if (auto first = nhl::c1::Parse(AgreeWithRelay(relay_port, out, c.x))) {
      // Load the first copy's archive where it differs from ours (see the top of this file).
      const bool same = first->archive == c.archive && first->take_tick == c.take_tick;
      // The ordinal starts over every period: an answer from another period (its X a period
      // away) would put every copy back to that faceoff, period, score and clock included.
      const uint32_t apart = first->x > c.x ? first->x - c.x : c.x - first->x;
      // Nor another faceoff's with the same ordinal inside that window: overtime faceoffs and
      // shootout attempts come seconds apart, and a relay keyed on the ordinal alone answered a
      // shootout attempt with an overtime faceoff's checkpoint, so the match went back to it
      // (issue #368). Copies of one faceoff share its milestone's take tick; two faceoffs never do.
      const bool same_faceoff =
          first->ordinal == c.ordinal && apart <= kAgreeMaxApart && first->take_tick == c.take_tick;
      if (!same_faceoff || first->archive.empty() || first->archive.size() > kArchiveCapacity) {
        REXLOG_WARN("[c1] checkpoint X {}: relay sent X {} (ordinal {}, take tick {} vs ours {}, {} archive bytes): "
                    "kept ours",
                    c.x, first->x, first->ordinal, first->take_tick, c.take_tick, first->archive.size());
      } else if (!same) {
        size_t differ = 0;
        for (size_t i = 0; i < std::min(first->archive.size(), c.archive.size()); ++i)
          differ += first->archive[i] != c.archive[i];
        std::memcpy(REX_RAW_ADDR(buffer), first->archive.data(), first->archive.size());
        REX_STORE_U32(archive + 8, buffer + uint32_t(first->archive.size()));
        REX_STORE_U32(mgr + 0xC, first->take_tick);
        loaded_source = "first";
        REXLOG_WARN("[c1] checkpoint X {}: our archive differed from the first copy's ({} of {} bytes, {} vs {} "
                    "long, take tick {} vs {}): loading the first copy's (hash {:016x})",
                    c.x, differ, first->archive.size(), used, first->archive.size(), c.take_tick, first->take_tick,
                    Fnv(first->archive.data(), first->archive.size()));
      }
      if (same_faceoff) {
        std::string differ;
        for (const auto& [object, bits] : first->scales) {
          g_agreed_scales[object] = bits;
          const auto own = std::find_if(c.scales.begin(), c.scales.end(), [&](const auto& s) { return s.first == object; });
          if (own != c.scales.end() && own->second != bits) {
            float a = 0, b = 0;
            std::memcpy(&a, &own->second, 4);
            std::memcpy(&b, &bits, 4);
            differ += fmt::format(" {}:{:.4f}->{:.4f}", object, a, b);
          }
        }
        if (!differ.empty())
          REXLOG_WARN("[c1] checkpoint X {}: our height scales differed from the first copy's, using its:{}", c.x,
                      differ);
      }
      if (first->ordinal == c.ordinal && (first->x != c.x || first->seq_x != c.seq_x))
        REXLOG_INFO("[c1] faceoff {}: local X {} seq {}, agreed source X {} seq {}",
                    c.ordinal, c.x, c.seq_x, first->x, first->seq_x);
    }
    uint32_t loaded_end = 0, loaded_tick = 0;
    const bool archive_ok = GuestReadable(base, archive + 8, 4) && ReadU32(base, archive + 8, loaded_end) &&
                            loaded_end >= buffer && loaded_end - buffer <= kArchiveCapacity &&
                            GuestReadable(base, buffer, loaded_end - buffer);
    const bool tick_ok = ReadU32(base, mgr + 0xC, loaded_tick);
    if (archive_ok && tick_ok) {
      const uint32_t loaded_used = loaded_end - buffer;
      REXLOG_INFO("[faceoff-state] kind=archive X={} R={} hash={:016x} take_tick={} source={}", c.x, c.r,
                  Fnv(static_cast<const uint8_t*>(REX_RAW_ADDR(buffer)), loaded_used), loaded_tick, loaded_source);
    } else {
      REXLOG_INFO("[faceoff-state] kind=archive X={} R={} hash=unavailable take_tick={} source={} valid=0", c.x,
                  c.r, loaded_tick, loaded_source);
    }
  }
  if (!g_dir.empty()) {
    const std::string path = g_dir + "\\c1_" + std::to_string(c.x) + "_s" + std::to_string(slot) + ".bin";
    std::thread([path, out = std::move(out)] {
      // Written then renamed, so a reader never sees half a file.
      const std::string tmp = path + ".tmp";
      if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
      }
    }).detach();
  }
  __imp__sub_8341C8C8(ctx, base);
}

// Faceoff phase 1 places the seven current on-ice skaters per team. Read the phase before
// calling through, then take the diagnostic snapshot only after the game's placement returns.
//
// The placement (sub_833CFFF8 -> sub_833CFBE0) pushes a skater out from the dot by his height scale,
// float[u32[player + 0xB0] + 0x1C] (sub_8330BB80: height in inches 67-81 / 73), which the C1 archive
// does not hold. Presentation events (sub_83482830, sub_8351A7D0) and the faceoff's own draw
// (sub_833DF850) rewrite that word, so copies that skipped the opening's STORYTELLER at different
// records placed the same skaters differently from byte-identical archives (prod game 5119,
// 2026-11-27: three wingers at x1.0411 / x1.0273 = 76/73, 75/73 on one copy, on the spot on the
// other; the relay saw the split at the next checkpoint). Online (players and spectators), every
// on-ice skater's scale is set from his height (what the game's own writers set) before the
// placement, on every copy.
// NHL_FACEOFF_SCALE=0 leaves them alone.
namespace {
// Rig only (NHL_TEST_FACEOFF_SCALE=<scale>[@<profile name>]): at the first phase 1 this copy (the one
// signed in as that NHL_PROFILE_NAME, or every copy) sets team 0's first on-ice skater's scale to that
// value, as a skipped presentation left prod's copies apart.
void TestSkewScale(uint8_t* base) {
  static const float skew = [] {
    const char* v = std::getenv("NHL_TEST_FACEOFF_SCALE");
    if (!v) return 0.f;
    const std::string s = v;
    const size_t at = s.find('@');
    const char* me = std::getenv("NHL_PROFILE_NAME");
    if (at != std::string::npos && (!me || s.substr(at + 1) != me)) return 0.f;
    return float(std::atof(s.substr(0, at).c_str()));
  }();
  static bool done = false;
  if (skew <= 0 || done) return;
  uint32_t ts = 0;
  if (!ReadU32(base, kTeamStrategy, ts) || !GuestReadable(base, ts + 0x1A8, 28)) return;
  for (uint32_t position = 0; position < 7; ++position) {
    const uint32_t player = REX_LOAD_U32(ts + 0x1A8 + position * 4);
    if (!GuestReadable(base, player, 0xB4) || REX_LOAD_U32(player + 40) == 1) continue;
    const uint32_t scale = REX_LOAD_U32(player + 0xB0);
    if (!GuestReadable(base, scale + 0x1C, 4)) continue;
    uint32_t bits = 0;
    std::memcpy(&bits, &skew, 4);
    REX_STORE_U32(scale + 0x1C, bits);
    done = true;
    REXLOG_WARN("[faceoff-state] test: object {} scale set to {:.4f}", ObjectIndex(base, player), skew);
    return;
  }
}

void CanonicalScales(PPCContext& ctx, uint8_t* base, uint32_t stream_index) {
  static const bool on = [] { const char* v = std::getenv("NHL_FACEOFF_SCALE"); return !(v && *v == '0'); }();
  TestSkewScale(base);
  if (!on) return;
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - 128);
  std::string changed;
  for (uint32_t team = 0; team < 2; ++team) {
    uint32_t ts = 0;
    if (!ReadU32(base, kTeamStrategy + team * 4, ts) || !GuestReadable(base, ts + 0x1A8, 28)) continue;
    for (uint32_t position = 0; position < 7; ++position) {
      const uint32_t player = REX_LOAD_U32(ts + 0x1A8 + position * 4);
      const uint32_t object = ObjectIndex(base, player);
      uint32_t bits = 0;
      if (!HeightScale(ctx, base, player, object, bits)) continue;  // goalies: own path
      // Copies could disagree on a human's height (prod games 6245 and 6247, 2026-12-05: the
      // team-0 RD placed one height step apart on 2 of 10 copies, out of step from the first
      // record), so the faceoff agreement's scales win over this copy's own.
      if (object < 40 && g_agreed_scales[object]) bits = g_agreed_scales[object];
      const uint32_t scale = REX_LOAD_U32(player + 0xB0);
      const uint32_t had = REX_LOAD_U32(scale + 0x1C);
      if (had == bits) continue;
      REX_STORE_U32(scale + 0x1C, bits);
      float was = 0, want = 0;
      std::memcpy(&was, &had, 4);
      std::memcpy(&want, &bits, 4);
      c.r3.u64 = REX_LOAD_U32(player + 80);
      c.f1.f64 = double(want);  // the scale argument, as sub_8330BB80 left it for the game's writers
      sub_8332DCD0(c, base);  // the model's scale, as the game's writers do after the store
      changed += fmt::format(" {}:{} {:.4f}->{:.4f}", team, ObjectIndex(base, player), was, want);
    }
  }
  if (!changed.empty()) REXLOG_INFO("[faceoff-state] kind=scale R={} set from height:{}", stream_index, changed);
}
}  // namespace

extern "C" REX_FUNC(sub_833DEAE0) {
  uint32_t phase = 0;
  const bool relay_player = nhl::observer::RelayPort() != 0 && !nhl::observer::On();
  const bool phase1 = relay_player && ReadU32(base, kAD + 0x48, phase) && phase == 1;
  const uint32_t stream_index = nhl::probe::StreamIndex();
  static bool logged = false;
  static uint32_t last_stream_index = 0;
  const bool log_after = phase1 && (!logged || stream_index != last_stream_index);
  // Spectators replay the same input stream, so they set the same scales (the placement logs
  // after the call stay player-only).
  const bool lockstep = nhl::observer::RelayPort() != 0 || nhl::observer::On();
  uint32_t any_phase = 0;
  if (lockstep && ReadU32(base, kAD + 0x48, any_phase) && any_phase == 1) CanonicalScales(ctx, base, stream_index);
  __imp__sub_833DEAE0(ctx, base);
  if (log_after) {
    logged = true;
    last_stream_index = stream_index;
    LogFaceoffState(base, stream_index);
  }
}
