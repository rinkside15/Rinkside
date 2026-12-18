// Xbox Live emulation for the game's native online mode (see online.h).
//
// Every hook here overrides a guest import the SDK implements as a stub or as
// "offline". With NHL_ONLINE unset each one chains straight to the SDK's own
// export in rexruntime (looked up by name: the DLL exports every symbol, and
// our definition shadows it only for the guest dispatch table).

#include "online/client/network/online.h"
#include "shared/diagnostics/test_events.h"
#include "online/client/social/attention.h"
#include "shared/diagnostics/dev_watch.h"
#include "online/client/lobby/lobby_pictures.h"
#include "offline/mods/mods.h"
#include "online/client/social/voice.h"
#include "shared/performance/frame_pacing.h"
#include "online/client/network/direct_path.h"
#include "online/client/gm-connected/gmc32.h"
#include "online/client/network/peer_address.h"
#include "offline/pwhl/save_convert.h"
#include "offline/rosters/roster_upgrade.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/hook.h>
#include <rex/kernel/xboxkrnl/threading.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xenumerator.h>
#include <rex/system/xevent.h>
// xsocket.h declares enums named like winsock's AF_INET / SOCK_* macros.
#pragma push_macro("AF_INET")
#pragma push_macro("SOCK_STREAM")
#pragma push_macro("SOCK_DGRAM")
#undef AF_INET
#undef SOCK_STREAM
#undef SOCK_DGRAM
#include <rex/system/xsocket.h>
#pragma pop_macro("SOCK_DGRAM")
#pragma pop_macro("SOCK_STREAM")
#pragma pop_macro("AF_INET")
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace {
void StartTunnelReceiver();  // the tunnel's receive thread (Datagram sockets, below)
// A datagram from a player as the tunnel brings it (Datagram sockets, below); the direct path's too.
void DeliverTunnelDatagram(uint32_t ip, uint16_t port, uint16_t dport, const char* data, int n);
}  // namespace

namespace nhl::online {
namespace {

// The last screen opened is an online game-setup one (OnAssetOpen): the left
// stick's invite list is for those screens only (LeftStickInvites).
std::atomic<bool> g_in_inviteable_game_setup{false};

// Case-insensitive, either slash.
bool PathContains(std::string_view path, std::string_view needle) {
  if (needle.size() > path.size()) return false;
  for (size_t i = 0; i <= path.size() - needle.size(); ++i) {
    size_t j = 0;
    for (; j < needle.size(); ++j) {
      char a = path[i + j], b = needle[j];
      if (a == '/') a = '\\';
      if (b == '/') b = '\\';
      if (a >= 'A' && a <= 'Z') a = char(a + ('a' - 'A'));
      if (b >= 'A' && b <= 'Z') b = char(b + ('a' - 'A'));
      if (a != b) break;
    }
    if (j == needle.size()) return true;
  }
  return false;
}

struct Config {
  bool enabled = false;
  int trace = 0;
  uint32_t server = 0;  // network order
  uint32_t local = 0;   // network order: this console's own address (LocalAddr: the tunnel's, once it has one)
  bool pinned = false;
  uint32_t bind = 0;    // NHL_ONLINE_IP: sockets bound to INADDR_ANY bind here
  SOCKET tunnel = INVALID_SOCKET;  // NHL_ONLINE_TUNNEL, connected (see JoinTunnel)
};

uint32_t ParseIp(const char* s) {
  in_addr a{};
  return (s && *s && inet_pton(AF_INET, s, &a) == 1) ? a.s_addr : 0;
}

// An IPv4 literal or a host name (the launcher passes its server's).
uint32_t ResolveHost(const char* s) {
  if (const uint32_t ip = ParseIp(s)) return ip;
  if (!s || !*s) return 0;
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  uint32_t ip = 0;
  if (getaddrinfo(s, nullptr, &hints, &res) == 0 && res) {
    ip = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
  }
  return ip;
}

// First non-loopback IPv4 of this host (what a LAN peer would reach us at).
uint32_t PrimaryLanIp() {
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  // Connecting a UDP socket sends nothing; it just picks the outbound route.
  SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  uint32_t ip = 0;
  if (s != INVALID_SOCKET) {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &dst.sin_addr);
    if (::connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == 0) {
      sockaddr_in me{};
      int len = sizeof(me);
      if (::getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0) ip = me.sin_addr.s_addr;
    }
    ::closesocket(s);
  }
  return ip ? ip : htonl(INADDR_LOOPBACK);
}

std::string IpStr(uint32_t net) {
  char buf[INET_ADDRSTRLEN] = {};
  in_addr a{};
  a.s_addr = net;
  inet_ntop(AF_INET, &a, buf, sizeof(buf));
  return buf;
}

// The XUID profile.cpp signs in with (FNV-1a of the lowercased profile name in
// the Live form), which keeps a player's tunnel address the same across runs.
uint64_t TunnelXuid() {
  std::string name = nhl::online::ProfileIdName();
  name.resize(std::min<size_t>(name.size(), 15));
  uint32_t h = 2166136261u;
  for (char ch : name) h = (h ^ uint8_t(std::tolower(uint8_t(ch)))) * 16777619u;
  return 0x0009000000000000ull | h;
}

// Ping to the server: every keepalive HELLO carries a fresh nonce, and the
// WELCOME that echoes it closes the round trip (ServerPingMs, the F1 counter).
std::atomic<uint32_t> g_ping_nonce{0};
std::atomic<int64_t> g_ping_sent_us{0};
std::atomic<int64_t> g_ping_reply_us{0};  // when the last answer came (0: none yet)
std::atomic<int> g_ping_ms{-1};
constexpr auto kPingEvery = std::chrono::seconds(2);

int64_t PingNowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void NotePingSent(uint32_t nonce) {
  g_ping_sent_us.store(PingNowUs());
  g_ping_nonce.store(nonce);
}

// The virtual address the tunnel gives this console (network order; 0: none yet). Every WELCOME
// carries it: the first can come after startup's short handshake gave up, and the server hands
// out another one when the player's endpoint changed or the tunnel restarted.
std::atomic<uint32_t> g_tunnel_address{0};

// A WELCOME (tunnel kind 2): the answer to the last HELLO, if its nonce matches (which also keeps
// a forged WELCOME from moving the address).
void OnTunnelWelcome(const char* p, int n) {
  if (n < 16) return;
  uint32_t nonce = 0, vip = 0;
  std::memcpy(&nonce, p + 8, 4);
  if (nonce != g_ping_nonce.load()) return;
  std::memcpy(&vip, p + 12, 4);
  if (vip && g_tunnel_address.exchange(vip) != vip) REXLOG_INFO("[online] tunnel address {}", IpStr(vip));
  const int64_t now = PingNowUs();
  const int ms = int((now - g_ping_sent_us.load() + 500) / 1000);
  // Smoothed a little so the number doesn't jump around every reading.
  const int prev = g_ping_ms.load();
  g_ping_ms.store(prev < 0 ? ms : (prev * 3 + ms + 2) / 4);
  g_ping_reply_us.store(now);
}

// NHL_ONLINE_TUNNEL=<host>:<port>: the server's game tunnel (online/matchserver,
// Tunnel). Peer traffic goes through it, so nobody needs a forwarded port: the
// tunnel gives this console a virtual address in 10.66/16, which it advertises
// in its XNADDR, and datagrams to such addresses are sent to the tunnel, which
// forwards them. Returns whether the tunnel socket is up (false: play direct); the address
// comes with the first WELCOME (g_tunnel_address).
bool JoinTunnel(Config& c, const char* spec) {
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  std::string host = spec;
  const size_t colon = host.rfind(':');
  const int port = colon == std::string::npos ? 47801 : std::atoi(host.c_str() + colon + 1);
  if (colon != std::string::npos) host.resize(colon);
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(uint16_t(port));
  dst.sin_addr.s_addr = ResolveHost(host.c_str());
  SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET || !dst.sin_addr.s_addr ||
      ::connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) != 0) {
    if (s != INVALID_SOCKET) ::closesocket(s);
    return false;
  }
  DWORD timeout_ms = 1500;
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
  const uint32_t nonce = std::random_device{}();
  const uint64_t xuid = TunnelXuid();
  // HELLO: nonce, XUID, and the launcher's game ticket (NHL_ONLINE_TICKET), which
  // proves the account to the server (friends, invites, the Blaze sign-in).
  char hello[84] = {'N', 'H', 'L', 'T', 1, 0, 0, 0};
  std::memcpy(hello + 8, &nonce, 4);
  std::memcpy(hello + 12, &xuid, 8);
  int hello_len = 20;
  if (const char* ticket = std::getenv("NHL_ONLINE_TICKET"); ticket && *ticket) {
    const size_t n = std::min<size_t>(std::strlen(ticket), sizeof(hello) - 20);
    std::memcpy(hello + 20, ticket, n);
    hello_len += int(n);
  }
  // Short: Cfg() runs this on whichever thread asks first, the render thread too. A server that
  // answers later is heard by the keepalive below, whose first WELCOME sets the address; until
  // then the game advertises its own address and plays direct.
  for (int attempt = 0; attempt < 2 && !g_tunnel_address.load(); ++attempt) {
    NotePingSent(nonce);
    ::send(s, hello, hello_len, 0);
    char reply[64];
    const int n = ::recv(s, reply, sizeof(reply), 0);
    if (n >= 16 && std::memcmp(reply, "NHLT", 4) == 0 && reply[4] == 2) OnTunnelWelcome(reply, n);
  }
  timeout_ms = 0;
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
  c.tunnel = s;
  // The direct path's socket, on the tunnel socket's own address so the server sees both from one
  // address (online/client/network/direct_path.h).
  static SOCKET tunnel_socket = s;
  sockaddr_in own{};
  int own_len = sizeof(own);
  ::getsockname(s, reinterpret_cast<sockaddr*>(&own), &own_len);
  nhl::online::direct::Hooks hooks;
  hooks.deliver = [](uint32_t ip, uint16_t port, uint16_t dport, const char* data, int n) {
    DeliverTunnelDatagram(ip, port, dport, data, n);
  };
  hooks.to_tunnel = [](const char* data, int n) { ::send(tunnel_socket, data, n, 0); };
  hooks.server_ping = [] { return ServerPingMs(); };
  hooks.my_vip = [] { return g_tunnel_address.load(); };
  nhl::online::direct::Start(hooks, dst.sin_addr.s_addr, uint16_t(port), xuid, own.sin_addr.s_addr);
  // Re-register every couple of seconds: keeps the tunnel's entry (it drops idle
  // ones) and the router's mapping alive, and each answer (to the receive thread)
  // is a ping reading. A HELLO from a registered game is a lookup and a reply on
  // the server, so this is cheap.
  std::thread([s, hello_copy = std::string(hello, size_t(hello_len)),
               next = uint32_t(nonce)]() mutable {
    for (;;) {
      std::this_thread::sleep_for(kPingEvery);
      StartTunnelReceiver();  // reads the answers (and so the address, if the handshake had none)
      ++next;
      std::memcpy(hello_copy.data() + 8, &next, 4);
      NotePingSent(next);
      ::send(s, hello_copy.data(), int(hello_copy.size()), 0);
    }
  }).detach();
  return true;
}

const Config& Cfg() {
  static const Config c = [] {
    Config c;
    const char* on = std::getenv("NHL_ONLINE");
    if (!on || !*on || std::strcmp(on, "0") == 0) return c;
    // Mods (offline/mods/mods.h) change the game's files or values: a match stays in step only when every
    // player runs the same, so a game with mods on stays offline.
    if (nhl::mods::Active()) {
      REXLOG_WARN("[online] off: mods are on ({}). Turn them off to play online.", nhl::mods::Summary());
      return c;
    }
    c.enabled = true;
    if (const char* t = std::getenv("NHL_ONLINE_TRACE")) c.trace = std::atoi(t);
    c.server = ResolveHost(std::getenv("NHL_ONLINE_SERVER"));
    if (!c.server) c.server = htonl(INADDR_LOOPBACK);
    c.local = ParseIp(std::getenv("NHL_ONLINE_IP"));
    c.pinned = c.local != 0;
    c.bind = c.local;
    if (!c.local) c.local = PrimaryLanIp();
    if (const char* tunnel = std::getenv("NHL_ONLINE_TUNNEL"); tunnel && *tunnel) {
      if (!JoinTunnel(c, tunnel))
        REXLOG_WARN("[online] game tunnel {} could not be reached; connecting to players directly", tunnel);
      else if (!g_tunnel_address.load())
        REXLOG_WARN("[online] game tunnel {} did not answer yet; connecting to players directly until it does",
                    tunnel);
    }
    const uint32_t vip = g_tunnel_address.load();
    REXLOG_INFO("[online] enabled: server {} local {}{}{}", IpStr(c.server), IpStr(vip ? vip : c.local),
                c.pinned ? " (pinned)" : "", c.tunnel != INVALID_SOCKET ? " (tunnel)" : "");
    return c;
  }();
  return c;
}

}  // namespace

bool Enabled() { return Cfg().enabled; }
bool Trace() { return Cfg().trace > 0; }
uint32_t ServerAddr() { return Cfg().server; }
uint32_t LocalAddr() {
  const uint32_t vip = g_tunnel_address.load();
  return vip ? vip : Cfg().local;
}
bool PinnedLocalAddr() { return Cfg().pinned; }

uint64_t OnlineXuid(uint64_t offline_xuid) {
  return 0x0009000000000000ull | (offline_xuid & 0x0000FFFFFFFFFFFFull);
}

std::string ProfileIdName() {
  for (const char* var : {"NHL_PROFILE_ID", "NHL_PROFILE_NAME"})
    if (const char* v = std::getenv(var); v && *v) return v;
  return "Player";
}

}  // namespace nhl::online

namespace {

using nhl::online::Cfg;
using nhl::online::IpStr;
using nhl::online::LocalAddr;
using nhl::online::OnTunnelWelcome;
using PPCFn = void (*)(PPCContext&, uint8_t*);

// The SDK's own implementation of a guest import, from rexruntime's exports.
PPCFn SdkImport(const char* name) {
  // Dev builds link the RelWithDebInfo runtime, release builds the Release one.
  static HMODULE runtime = [] {
    HMODULE m = GetModuleHandleA("rexruntimerd.dll");
    return m ? m : GetModuleHandleA("rexruntime.dll");
  }();
  auto fn = runtime ? reinterpret_cast<PPCFn>(GetProcAddress(runtime, name)) : nullptr;
  if (!fn) REXLOG_ERROR("[online] rexruntime does not export {}", name);
  return fn;
}

#define NHL_SDK(name)                                       \
  static const PPCFn sdk_fn = SdkImport("__imp__" #name);   \
  auto CallSdk = [&] { if (sdk_fn) sdk_fn(ctx, base); }

uint32_t LoadBE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::byteswap(v);
}
void StoreBE32(uint8_t* p, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 4);
}
uint64_t LoadBE64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return std::byteswap(v);
}
void StoreBE64(uint8_t* p, uint64_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 8);
}
void StoreBE16(uint8_t* p, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 2);
}
uint32_t StackArg(PPCContext& ctx, uint8_t* base, int index) {
  // Args past r10 live in the caller's parameter save area (low word of each
  // 8-byte slot), starting with the 9th at r1+0x54.
  return LoadBE32(base + ctx.r1.u32 + 0x54 + (index - 8) * 8);
}

// The last remote peer, from XNetXnAddrToInAddr or an arriving datagram
// (network order).
std::atomic<uint32_t> g_last_peer{0};
// The peer XNetXnAddrToInAddr resolved for this game (0: none). A joiner resolves its host and
// keeps sending there: an arriving datagram (anyone on the tunnel can send one, and the last
// game's opponent may still be sending) sets g_last_peer only on a console that resolved nobody,
// a host, which never resolves its joiner and learns it from its first packets. Cleared when the
// game is left (SetInGame) and when this console creates a session to host (OnSessionRequest).
std::atomic<uint32_t> g_resolved_peer{0};

// An arriving datagram's sender (see g_resolved_peer).
void LearnLastPeer(uint32_t ip) {
  if (!g_resolved_peer.load()) g_last_peer.store(ip);
}

// ProtoTunnel's client ids -> their addresses (network order). With one peer the
// last one is right; a host with two or more clients sends each packet to the client
// its tunnel names (sub_82595A78). A client's first packets carry its client id in the
// clear (ProtoTunnel's connect header), so the first packets from each address are
// kept and searched for the ids the host's tunnels name.
thread_local uint32_t t_tunnel_client = 0;  // the client id of the tunnel sending now, 0: none
std::mutex g_peer_mutex;
std::unordered_map<uint32_t, uint32_t> g_peer_of_client;            // under g_peer_mutex
std::unordered_map<uint32_t, std::vector<std::vector<uint8_t>>> g_first_packets;  // by address

constexpr size_t kPeerPackets = 24, kPeerBytes = 48;

void LearnPeer(const uint8_t* data, int length, uint32_t ip) {
  // QoS / dedicated-relay replies are not player addresses. Remembering the
  // server here redirects a later XLSP-addressed friend packet back to it and
  // also lets server payloads pollute ProtoTunnel's client-id address lookup.
  if (length <= 0 || !nhl::online::ShouldLearnDatagramPeer(
                         ip, LocalAddr(), Cfg().server, htonl(INADDR_LOOPBACK))) return;
  LearnLastPeer(ip);
  std::lock_guard lock(g_peer_mutex);
  auto& kept = g_first_packets[ip];
  if (kept.size() < kPeerPackets) kept.emplace_back(data, data + std::min<size_t>(size_t(length), kPeerBytes));
}

// The address of the peer whose ProtoTunnel client id is `client` (0: not known yet).
uint32_t PeerFor(uint32_t client) {
  std::lock_guard lock(g_peer_mutex);
  if (auto it = g_peer_of_client.find(client); it != g_peer_of_client.end()) return it->second;
  const uint8_t id[4] = {uint8_t(client >> 24), uint8_t(client >> 16), uint8_t(client >> 8), uint8_t(client)};
  for (const auto& [ip, packets] : g_first_packets)
    for (const auto& packet : packets)
      if (std::search(packet.begin(), packet.end(), id, id + 4) != packet.end()) {
        g_peer_of_client[client] = ip;
        if (Cfg().trace) REXLOG_INFO("[online] tunnel client {:08X} is {}", client, IpStr(ip));
        return ip;
      }
  if (Cfg().trace) {  // once per client: what was searched
    static std::set<uint32_t> missed;
    if (missed.insert(client).second) {
      size_t n = 0;
      for (const auto& kv : g_first_packets) n += kv.second.size();
      REXLOG_INFO("[online] tunnel client {:08X}: not in the first packets of {} addresses ({} packets)", client,
                  g_first_packets.size(), n);
    }
  }
  return 0;
}

void SignalEvent(uint32_t handle) {
  if (!handle) return;
  if (auto ev = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XEvent>(handle)) ev->Set(0, false);
}

uint32_t GuestAlloc(uint32_t size) {
  uint32_t p = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
  if (p) std::memset(REX_KERNEL_MEMORY()->TranslateVirtual<uint8_t*>(p), 0, size);
  return p;
}

// Per-instance identity: 6-byte "MAC" and machine id derived from the local
// address + XUID, so two copies on one PC are distinct consoles.
uint64_t Identity() {
  static const uint64_t id = [] {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) {
      for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (i * 8)) & 0xFF)) * 1099511628211ull;
    };
    mix(LocalAddr());
    if (std::getenv("NHL_PROFILE_ID") || std::getenv("NHL_PROFILE_NAME")) {
      for (char c : nhl::online::ProfileIdName()) mix(uint8_t(c));
    }
    return h;
  }();
  return id;
}
void IdentityMac(uint8_t out[6]) {
  uint64_t id = Identity();
  for (int i = 0; i < 6; ++i) out[i] = uint8_t(id >> (i * 8));
  out[0] = (out[0] & 0xFE) | 0x02;  // locally administered, unicast
}

constexpr uint32_t kXnAddrStatic = 0x04, kXnAddrGateway = 0x20, kXnAddrDns = 0x40,
                   kXnAddrOnline = 0x80;

// XNADDR (36 bytes): in_addr ina @0, in_addr inaOnline @4, be16 wPortOnline @8,
// abEnet[6] @10, abOnline[20] @16.
void FillXnAddr(uint8_t* x) {
  std::memset(x, 0, 36);
  const uint32_t ip = LocalAddr();
  std::memcpy(x + 0, &ip, 4);
  std::memcpy(x + 4, &ip, 4);
  StoreBE16(x + 8, 3074);
  IdentityMac(x + 10);
  const uint64_t id = Identity();
  std::memcpy(x + 16, &id, 8);
}

bool IsOurXnAddr(const uint8_t* x) {
  uint8_t mac[6];
  IdentityMac(mac);
  return std::memcmp(x + 10, mac, 6) == 0;
}

// Trace helper for pass-through imports.
// Each import's callers, the first time each one calls (trace 1): what a stuck screen
// keeps calling, without per-call logging.
void TraceCaller(const char* name, uint32_t lr) {
  if (!Cfg().trace) return;
  static std::mutex m;
  static std::set<std::pair<const char*, uint32_t>> seen;
  {
    std::lock_guard lock(m);
    if (!seen.emplace(name, lr).second) return;
  }
  REXLOG_INFO("[online] caller {:08X} -> {}", lr, name);
}

void TraceCall(const char* name, const uint32_t (&a)[6], uint32_t ret) {
  REXLOG_INFO("[online] {}({:08X}, {:08X}, {:08X}, {:08X}, {:08X}, {:08X}) -> {:08X}", name, a[0],
              a[1], a[2], a[3], a[4], a[5], ret);
}

}  // namespace

// Pass-through with trace (level 1 = always, level 2 = only with
// NHL_ONLINE_TRACE>=2, for the per-packet calls).
// The SDK's sockets return SOCKET_ERROR without setting the guest's last error
// (or set ERROR_GEN_FAILURE), so a non-blocking connect/recv looks like a hard
// failure instead of WSAEWOULDBLOCK. Winsock error codes match the 360's, so
// hand the host's error to the guest. Clearing first keeps errors the SDK
// raises itself (WSAENOTSOCK...) when it never reached host winsock.
void ForwardWsaError(PPCContext& ctx, uint8_t* base, int host_error) {
  static const PPCFn set_error = SdkImport("__imp__NetDll_WSASetLastError");
  if (ctx.r3.u32 != 0xFFFFFFFFu || !host_error || !set_error) return;
  const uint64_t ret = ctx.r3.u64;
  ctx.r3.u64 = uint32_t(host_error);
  set_error(ctx, base);
  ctx.r3.u64 = ret;
}

#define NHL_TRACE_IMPORT(fn, level)                                                         \
  REX_HOOK_RAW(__imp__##fn) {                                                               \
    NHL_SDK(fn);                                                                            \
    const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,                              \
                           ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};                             \
    TraceCaller(#fn, uint32_t(ctx.lr));                                                     \
    CallSdk();                                                                              \
    if (Cfg().trace >= (level)) TraceCall(#fn, a, ctx.r3.u32);                              \
  }

// NHL_TRACE_IMPORT for calls that end in host winsock (see ForwardWsaError).
#define NHL_SOCKET_IMPORT(fn, level)                                                        \
  REX_HOOK_RAW(__imp__##fn) {                                                               \
    NHL_SDK(fn);                                                                            \
    const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,                              \
                           ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};                             \
    WSASetLastError(0);                                                                     \
    CallSdk();                                                                              \
    ForwardWsaError(ctx, base, WSAGetLastError());                                          \
    if (Cfg().trace >= (level)) TraceCall(#fn, a, ctx.r3.u32);                              \
  }

NHL_TRACE_IMPORT(NetDll_WSAStartup, 1)
NHL_TRACE_IMPORT(NetDll_WSACleanup, 1)
NHL_TRACE_IMPORT(NetDll_XNetStartup, 1)
NHL_TRACE_IMPORT(NetDll_XNetCleanup, 1)
NHL_SOCKET_IMPORT(NetDll_shutdown, 1)
NHL_SOCKET_IMPORT(NetDll_setsockopt, 1)
NHL_SOCKET_IMPORT(NetDll_getsockopt, 1)
NHL_SOCKET_IMPORT(NetDll_ioctlsocket, 2)
NHL_SOCKET_IMPORT(NetDll_listen, 1)
NHL_SOCKET_IMPORT(NetDll_accept, 2)
NHL_SOCKET_IMPORT(NetDll_getpeername, 1)
NHL_SOCKET_IMPORT(NetDll_select, 2)
// recv and WSARecv also show the lobby pictures (online/client/lobby/lobby_pictures.h) which online
// players' names this game received.
REX_HOOK_RAW(__imp__NetDll_recv) {
  NHL_SDK(NetDll_recv);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  // (xnet, socket, buffer, length, flags)
  if (ctx.r3.s32 > 0 && uint32_t(ctx.r3.s32) <= a[3] && a[2])
    nhl::lobby_pictures::SawNetworkData(base + a[2], ctx.r3.u32);
  if (Cfg().trace >= 2) TraceCall("NetDll_recv", a, ctx.r3.u32);
}
REX_HOOK_RAW(__imp__NetDll_WSARecv) {
  NHL_SDK(NetDll_WSARecv);
  // (xnet, socket, buffers, count, bytes received, flags, overlapped, ...)
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  TraceCaller("NetDll_WSARecv", uint32_t(ctx.lr));
  CallSdk();
  // Finished right away: the buffers ({length, address} each) hold *bytes received.
  if (ctx.r3.u32 == 0 && a[2] && a[4] && a[3] && a[3] < 64) {
    uint32_t left = REX_LOAD_U32(a[4]);
    for (uint32_t i = 0; i < a[3] && left; ++i) {
      const uint32_t len = REX_LOAD_U32(a[2] + 8 * i), at = REX_LOAD_U32(a[2] + 8 * i + 4);
      const uint32_t n = std::min(len, left);
      if (at && n) nhl::lobby_pictures::SawNetworkData(base + at, n);
      left -= n;
    }
  }
  if (Cfg().trace >= 2) TraceCall("NetDll_WSARecv", a, ctx.r3.u32);
}
NHL_TRACE_IMPORT(NetDll_XNetDnsRelease, 1)
NHL_TRACE_IMPORT(NetDll_XNetQosListen, 1)
NHL_TRACE_IMPORT(NetDll_XNetQosRelease, 1)
namespace {
void OnSessionRequest(uint8_t* base, uint32_t msg, uint32_t buffer);  // Friends and invites
}  // namespace

// XLIVEBASE (0xFC) requests are the Live services; traced, and at level 2 with
// their caller and data (a pointer to the game's marshalled request comes first).
void TraceLiveRequest(const char* name, PPCContext& ctx, uint8_t* base, const uint32_t (&a)[6]) {
  if (a[0] != 0xFC || !Cfg().trace) {
    if (Cfg().trace >= 2) TraceCall(name, a, ctx.r3.u32);
    return;
  }
  TraceCall(name, a, ctx.r3.u32);
  if (Cfg().trace < 2) return;
  auto dump = [&](const char* what, uint32_t addr, uint32_t len) {
    if (addr < 0x10000 || addr >= 0xF0000000u) return;
    std::string hex;
    for (uint32_t i = 0; i < len; ++i) hex += fmt::format("{:02X}{}", base[addr + i], (i % 16 == 15) ? " | " : " ");
    REXLOG_INFO("[online]   {} @{:08X}: {}", what, addr, hex);
  };
  REXLOG_INFO("[online]   caller {:08X}", uint32_t(ctx.lr));
  dump("buffer", a[3], std::min<uint32_t>(a[4] ? a[4] : 64, 64));
  if (a[3] >= 0x10000 && a[3] < 0xF0000000u) dump("request", LoadBE32(base + a[3]), 512);
}

constexpr uint32_t kStringVerify = 0x5000C;  // XLIVEBASE message
constexpr uint32_t kArbitrationRegister = 0xB001A;  // XGI message

REX_HOOK_RAW(__imp__XMsgStartIORequest) {
  NHL_SDK(XMsgStartIORequest);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  if (Cfg().enabled && a[0] == 0xFB) OnSessionRequest(base, a[1], a[3]);
  // XSessionArbitrationRegister: the SDK reports it done without writing the results, and the
  // session manager (sub_825A0740) then reads the registrant count from its uncleared buffer. The
  // request (sub_830D96A8 builds it) holds the results size at +20 (at least 3592, the wrapper
  // checks) and the buffer at +24, which starts XSESSION_REGISTRATION_RESULTS {count,
  // registrants*}: none registered, so the game retries as it does on a short count.
  if (Cfg().enabled && a[0] == 0xFB && a[1] == kArbitrationRegister && a[3]) {
    const uint32_t size = LoadBE32(base + a[3] + 20), results = LoadBE32(base + a[3] + 24);
    if (results && size >= 8) std::memset(base + results, 0, 8);
  }
  // XStringVerify (Live's text check, e.g. a new Ultimate Team club's name):
  // every string passes. The SDK leaves the request failing, which the game
  // shows as a prohibited name. The request block (first word of the message)
  // holds the result buffer at +0x2C and its size (6 + 4 per string) at +0x30;
  // the result is packed: WORD count, HRESULT* results (at +2), the HRESULTs at +6.
  if (Cfg().enabled && a[0] == 0xFC && a[1] == kStringVerify && a[3]) {
    const uint32_t block = LoadBE32(base + a[3]);
    const uint32_t results = LoadBE32(base + block + 0x2C), size = LoadBE32(base + block + 0x30);
    const uint32_t count = size >= 6 ? (size - 6) / 4 : 0;
    if (results && count) {
      std::memset(base + results, 0, size);  // S_OK for each string
      base[results] = uint8_t(count >> 8);
      base[results + 1] = uint8_t(count);
      const uint32_t array = results + 6;
      for (int i = 0; i < 4; ++i) base[results + 2 + i] = uint8_t(array >> (24 - 8 * i));
    }
    if (a[2]) REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(a[2], 0, 0, size);  // length: the result
    if (Cfg().trace) REXLOG_INFO("[online] XStringVerify: {} string(s) pass", count);
    ctx.r3.u64 = a[2] ? 997 : 0;  // ERROR_IO_PENDING with an overlapped, as Live answers
    return;
  }
  const uint64_t lr = ctx.lr;
  CallSdk();
  ctx.lr = lr;
  TraceLiveRequest("XMsgStartIORequest", ctx, base, a);
}
REX_HOOK_RAW(__imp__XMsgStartIORequestEx) {
  NHL_SDK(XMsgStartIORequestEx);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  if (Cfg().enabled && a[0] == 0xFB) OnSessionRequest(base, a[1], a[3]);
  const uint64_t lr = ctx.lr;
  CallSdk();
  ctx.lr = lr;
  TraceLiveRequest("XMsgStartIORequestEx", ctx, base, a);
}
// The SDK never cancels anything: with wait = 1 it waits on the request's event
// whatever state the request is in, so a request still pending (one this layer
// never completes), or one whose event was already consumed, blocks the caller
// for good: the host of a Play a Friend game froze its online thread at the puck
// drop, lost Blaze 8 s later and the game was torn down. XAM completes a pending
// request with ERROR_CANCELLED (which signals its event) and has nothing to wait
// for on a finished one.
REX_HOOK_RAW(__imp__XMsgCancelIORequest) {
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  TraceCaller("XMsgCancelIORequest", uint32_t(ctx.lr));
  const uint32_t result = a[0] ? LoadBE32(base + a[0]) : 0;
  if (Cfg().trace) {
    REXLOG_INFO("[online] XMsgCancelIORequest({:08X}): result {:08X}, event {:08X}", a[0], result,
                a[0] ? LoadBE32(base + a[0] + 0xC) : 0);
  }
  if (result == 997) {  // ERROR_IO_PENDING
    REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(a[0], 1223, 1223, 0);  // ERROR_CANCELLED
  }
  ctx.r3.u64 = 0;
}
NHL_TRACE_IMPORT(XamShowSigninUI, 1)
NHL_TRACE_IMPORT(XamShowMessageBoxUI, 1)
NHL_TRACE_IMPORT(XamShowMessageBoxUIEx, 1)
NHL_TRACE_IMPORT(XamUserAreUsersFriends, 1)
NHL_TRACE_IMPORT(XamUserGetMembershipTierFromXUID, 1)
NHL_TRACE_IMPORT(XamUserGetOnlineCountryFromXUID, 1)
NHL_TRACE_IMPORT(XexCheckExecutablePrivilege, 1)

// GM Connected's league service: the game talks plain HTTP to the server (port 80, the
// XLSP mapping) and says nothing of who it is (Xbox Live's gateway did). Every request on
// such a connection gets the player's launcher ticket and XUID as headers, which the
// server's league service checks (online/matchserver/gmconnected.py). Only the first one
// did: the game keeps a connection for its next requests, and those went without a ticket,
// were refused, and the game said the RinkSide server was not available.
std::mutex g_league_mutex;
std::unordered_set<uint32_t> g_league_sockets;  // connected to the league service (guest handles)

// Whether `data` begins an HTTP request ("GET /... HTTP/1.1"), not more of one's body.
bool IsRequestStart(std::string_view data) {
  static constexpr std::string_view kMethods[] = {"GET /", "POST /", "PUT /", "DELETE /", "HEAD /"};
  const size_t eol = data.find("\r\n");
  if (eol == std::string_view::npos) return false;
  const std::string_view line = data.substr(0, eol);
  if (line.find(" HTTP/1.") == std::string_view::npos) return false;
  for (const auto m : kMethods)
    if (line.substr(0, m.size()) == m) return true;
  return false;
}

bool IsLeagueService(const uint8_t* sa) {
  uint32_t ip;
  std::memcpy(&ip, sa + 4, 4);
  return ((sa[2] << 8) | sa[3]) == 80 && Cfg().server && ip == Cfg().server;
}

std::string LeagueHeaders() {
  // X-RinkSide-Gmc: this build runs GM Connected leagues of 32 NHL teams (online/client/gm-connected/gmc32.h); the
  // league service keeps those leagues from games without it.
  std::string h = fmt::format("X-RinkSide-Xuid: {}\r\nX-RinkSide-Gmc: 32\r\n", nhl::online::TunnelXuid());
  if (const char* t = std::getenv("NHL_ONLINE_TICKET"); t && *t) h += fmt::format("X-RinkSide-Ticket: {}\r\n", t);
  return h;
}

// send(caller, s, buf, len, flags)
REX_HOOK_RAW(__imp__NetDll_send) {
  NHL_SDK(NetDll_send);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  const uint32_t sock = ctx.r4.u32, buf = ctx.r5.u32, len = ctx.r6.u32;
  bool league = false;
  if (Cfg().enabled && buf && len) {
    std::lock_guard lock(g_league_mutex);
    league = g_league_sockets.count(sock) > 0;
  }
  uint32_t extra = 0, copy = 0;
  if (league) {
    const char* data = reinterpret_cast<const char*>(base + buf);
    const std::string_view request(data, len);
    const size_t eol = request.find("\r\n");
    if (eol != std::string_view::npos && IsRequestStart(request)) {
      const std::string headers = LeagueHeaders();
      const uint32_t at = uint32_t(eol + 2);
      copy = GuestAlloc(len + uint32_t(headers.size()));
      if (copy) {
        std::memcpy(base + copy, data, at);
        std::memcpy(base + copy + at, headers.data(), headers.size());
        std::memcpy(base + copy + at + headers.size(), data + at, len - at);
        extra = uint32_t(headers.size());
        ctx.r5.u64 = copy;
        ctx.r6.u64 = len + extra;
      }
    }
  }
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  if (extra) {
    // The game counts what it gave: all of it when the headers went too.
    const int32_t sent = int32_t(ctx.r3.u32);
    if (sent >= int32_t(len + extra)) ctx.r3.u64 = len;
    else if (sent > 0) ctx.r3.u64 = uint32_t(std::max<int32_t>(0, sent - int32_t(extra)));
    REX_KERNEL_MEMORY()->SystemHeapFree(copy);
    if (Cfg().trace) REXLOG_INFO("[online] league request: {} bytes, +{} header bytes, sent {}", len, extra, sent);
  }
  if (Cfg().trace >= 2) TraceCall("NetDll_send", a, ctx.r3.u32);
}

bool IsLoopbackOrAny(uint32_t net) {
  return net == 0 || (ntohl(net) >> 24) == 127;
}

// GM Connected's league requests go to 127.0.0.1:80, a stand-in: NetConn names the XLSP site's
// address 127.0.0.1 (SocketControl 'xdns', sub_825782B0) and, once its XLSP lookup is done, adds
// a DirtySock remap {any address -> the site's address} (table at *0x83D93B08 + 8, applied by
// SocketConnect sub_82587210 / sub_825860E0 before the connect). A player's game lost that
// remap after an advance's requests timed out, and every league request after it went to the
// player's own PC: refused in 2 s, three times, then "This RinkSide server is currently not
// available (error: connection)", on every league and on Create, until a restart (seen in the
// game's memory: an empty remap table; rig: clearing the entry gives exactly that). The league
// service is never on the player's PC unless the server is: a port-80 connect to loopback (or
// to no address) goes to the server.
uint32_t LeagueTarget(const uint8_t* sa) {
  uint32_t ip;
  std::memcpy(&ip, sa + 4, 4);
  const uint16_t port = uint16_t((sa[2] << 8) | sa[3]);
  if (port != 80 || !IsLoopbackOrAny(ip) || IsLoopbackOrAny(Cfg().server)) return 0;
  return Cfg().server;
}

// sendto/connect: also log the destination (guest sockaddr_in: be16 family,
// be16 port, in_addr).
REX_HOOK_RAW(__imp__NetDll_connect) {
  NHL_SDK(NetDll_connect);
  const uint32_t sock = ctx.r4.u32, name = ctx.r5.u32;
  uint32_t moved_from = 0;
  bool moved = false;
  if (Cfg().enabled && name) {
    if (const uint32_t to = LeagueTarget(base + name)) {
      std::memcpy(&moved_from, base + name + 4, 4);
      std::memcpy(base + name + 4, &to, 4);
      moved = true;
      static std::atomic<int> logged{0};
      if (logged.fetch_add(1) < 20)
        REXLOG_WARN("[online] league connect to {}:80 (from {:08X}) sent to the server {} instead",
                    IpStr(moved_from), uint32_t(ctx.lr), IpStr(to));
    }
  }
  if (Cfg().enabled && name) {
    // A socket handle is used again after a close: one connected elsewhere is no longer the service's.
    std::lock_guard lock(g_league_mutex);
    if (IsLeagueService(base + name)) {
      g_league_sockets.insert(sock);
      // GM Connected is on: its league code counts 32 NHL teams (online/client/gm-connected/gmc32.cpp).
      nhl_gmc32_enter();
    } else {
      g_league_sockets.erase(sock);
    }
  }
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  // The game's own sockaddr keeps what it asked for.
  if (moved) std::memcpy(base + name + 4, &moved_from, 4);
  if (Cfg().trace && name) {
    const uint8_t* sa = base + name;
    uint32_t ip;
    std::memcpy(&ip, sa + 4, 4);
    REXLOG_INFO("[online] connect(sock {:08X}, {}:{}) -> {:08X}", sock, IpStr(ip),
                (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}


// bind(caller, s, sockaddr_in*, len): with a pinned local address, INADDR_ANY
// binds to it so each local copy owns its own address.
// UDP: the game's peer sockets, which two copies on one PC must keep apart. TCP
// (the Blaze connection) keeps the default route, or a copy pinned to
// 127.0.0.x could not reach a server on the internet.
bool IsUdpSocket(uint32_t socket) {
  auto object = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XSocket>(socket);
  if (!object) return false;
  int type = 0, len = sizeof(type);
  return ::getsockopt(SOCKET(object->native_handle()), SOL_SOCKET, SO_TYPE,
                      reinterpret_cast<char*>(&type), &len) == 0 &&
         type == SOCK_DGRAM;
}

// The port a socket stands for in the tunnel when the system could not give it the one the
// game asked for (see bind). LocalPort reports it instead of the real one.
std::mutex g_tunnel_port_mutex;
std::unordered_map<SOCKET, uint16_t> g_tunnel_port;  // native socket -> asked port

void SetTunnelPort(SOCKET native, uint16_t port) {
  std::lock_guard lock(g_tunnel_port_mutex);
  if (port) g_tunnel_port[native] = port; else g_tunnel_port.erase(native);
}

bool TunnelPortOf(SOCKET native, uint16_t& port) {
  std::lock_guard lock(g_tunnel_port_mutex);
  auto it = g_tunnel_port.find(native);
  if (it == g_tunnel_port.end()) return false;
  port = it->second;
  return true;
}

namespace {
void NoteBound(uint32_t socket, SOCKET native);  // the port the tunnel delivers to (below)
}  // namespace

REX_HOOK_RAW(__imp__NetDll_bind) {
  NHL_SDK(NetDll_bind);
  const uint32_t sock = ctx.r4.u32, name = ctx.r5.u32;
  uint8_t* sa = name ? base + name : nullptr;
  uint32_t orig_ip = 0;
  if (sa) std::memcpy(&orig_ip, sa + 4, 4);
  const bool swap = Cfg().enabled && Cfg().bind && sa && orig_ip == 0 && IsUdpSocket(sock);
  if (swap) std::memcpy(sa + 4, &Cfg().bind, 4);
  auto object = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XSocket>(sock);
  const SOCKET native = object ? SOCKET(object->native_handle()) : INVALID_SOCKET;
  if (native != INVALID_SOCKET) SetTunnelPort(native, 0);  // a reused handle starts clean
  const PPCContext before = ctx;
  WSASetLastError(0);
  CallSdk();
  int error = WSAGetLastError();
  // The peer socket asks for port 1000, which Linux keeps for root: under Wine/Proton the
  // bind fails (WSAEACCES) and the socket ends up on a port of the system's choosing. The
  // tunnel delivers peer datagrams by port, so neither side's datagrams ever reached the
  // other: no peer-hosted game (Online Versus) connected on Linux, while Team Play (to the
  // server) did. Through the tunnel the real port doesn't matter: bind any port and keep
  // the asked one as the socket's tunnel port (LocalPort). Also covers a port another
  // program holds.
  const uint16_t asked = sa ? uint16_t((sa[2] << 8) | sa[3]) : 0;
  if (ctx.r3.u32 != 0 && asked != 0 && native != INVALID_SOCKET && Cfg().enabled &&
      Cfg().tunnel != INVALID_SOCKET && IsUdpSocket(sock)) {
    ctx = before;
    sa[2] = sa[3] = 0;
    WSASetLastError(0);
    CallSdk();
    sa[2] = uint8_t(asked >> 8);
    sa[3] = uint8_t(asked);
    if (ctx.r3.u32 == 0) {
      SetTunnelPort(native, asked);
      sockaddr_in local{};
      int len = sizeof(local);
      ::getsockname(native, reinterpret_cast<sockaddr*>(&local), &len);
      REXLOG_WARN("[online] bind to port {} failed (error {}): bound port {} instead; the tunnel "
                  "still carries it as {}", asked, error, ntohs(local.sin_port), asked);
    }
    error = WSAGetLastError();
  }
  if (ctx.r3.u32 == 0 && native != INVALID_SOCKET && Cfg().enabled) NoteBound(sock, native);
  ForwardWsaError(ctx, base, error);
  if (swap) std::memcpy(sa + 4, &orig_ip, 4);
  if (Cfg().trace && sa) {
    REXLOG_INFO("[online] bind(sock {:08X}, {}:{}) -> {:08X}", sock,
                IpStr(swap ? Cfg().bind : orig_ip), (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}

// DWORD XNetGetTitleXnAddr(caller, XNADDR*)
// Dev: NHL_FIND_STRING=<text> logs where the game image holds that text (to
// find the code that uses it).
void FindStringOnce(uint8_t* base) {
  static std::once_flag once;
  std::call_once(once, [base] {
    const char* want = std::getenv("NHL_FIND_STRING");
    if (!want || !*want) return;
    const size_t n = std::strlen(want);
    for (uint32_t page = 0x82000000u; page < 0x84000000u; page += 0x10000) {
      MEMORY_BASIC_INFORMATION mbi{};
      if (!VirtualQuery(base + page, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
          (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        continue;
      const uint8_t* p = base + page;
      for (uint32_t i = 0; i + n <= 0x10000; ++i)
        if (p[i] == uint8_t(want[0]) && std::memcmp(p + i, want, n) == 0)
          REXLOG_INFO("[online] '{}' at {:08X}", want, page + i);
    }
    REXLOG_INFO("[online] searched the game image for '{}'", want);
  });
}

REX_HOOK_RAW(__imp__NetDll_XNetGetTitleXnAddr) {
  TraceCaller("XNetGetTitleXnAddr", uint32_t(ctx.lr));
  NHL_SDK(NetDll_XNetGetTitleXnAddr);
  if (!Cfg().enabled) return CallSdk();
  if (ctx.r4.u32) FillXnAddr(base + ctx.r4.u32);
  ctx.r3.u64 = kXnAddrStatic | kXnAddrGateway | kXnAddrDns | kXnAddrOnline;
  if (Cfg().trace > 1)
    REXLOG_INFO("[online] XNetGetTitleXnAddr -> {} from {:08X}", IpStr(LocalAddr()), uint32_t(ctx.lr));
}

// int XNetXnAddrToInAddr(caller, const XNADDR*, const XNKID*, IN_ADDR*)
REX_HOOK_RAW(__imp__NetDll_XNetXnAddrToInAddr) {
  TraceCaller("XNetXnAddrToInAddr", uint32_t(ctx.lr));
  NHL_SDK(NetDll_XNetXnAddrToInAddr);
  if (!Cfg().enabled) return CallSdk();
  const uint8_t* xna = ctx.r4.u32 ? base + ctx.r4.u32 : nullptr;
  uint32_t ip = 0;
  if (xna) {
    const uint32_t local = LocalAddr();
    if (IsOurXnAddr(xna)) {
      ip = local;
    } else {
      // ina (LAN) for a peer on our subnet, else inaOnline, which the server
      // sets to the public address it sees (online/blazeserver, UserSessions).
      uint32_t ina, online;
      std::memcpy(&ina, xna, 4);
      std::memcpy(&online, xna + 4, 4);
      const bool same_subnet = std::memcmp(&ina, &local, 3) == 0;
      const bool tunneled = (ntohl(ina) >> 16) == 0x0A42;  // 10.66/16: through the tunnel
      ip = (same_subnet || tunneled || !online) ? ina : online;
      if (ip) {
        g_last_peer.store(ip);
        g_resolved_peer.store(ip);
      }
    }
  }
  if (ctx.r6.u32) std::memcpy(base + ctx.r6.u32, &ip, 4);
  if (Cfg().trace) REXLOG_INFO("[online] XNetXnAddrToInAddr -> {}", IpStr(ip));
  ctx.r3.u64 = ip ? 0 : 0x2726;  // WSAEINVAL
}

// int XNetServerToInAddr(caller, IN_ADDR ina, DWORD service_id, IN_ADDR* out)
REX_HOOK_RAW(__imp__NetDll_XNetServerToInAddr) {
  TraceCaller("XNetServerToInAddr", uint32_t(ctx.lr));
  if (!Cfg().enabled) {
    ctx.r3.u64 = 0x2726;
    return;
  }
  // The server's own address (an Online Team Play dedicated server runs on the Blaze
  // server's machine too); no address: the Blaze server.
  const uint32_t ina = ctx.r4.u32, svc = ctx.r5.u32;
  uint32_t out = ina ? std::byteswap(ina) : Cfg().server;
  // A site on loopback is the server's own address only when the server is on this PC (the
  // XLSP remap the league service needs comes from these lookups: see LeagueTarget).
  if (IsLoopbackOrAny(out) && !IsLoopbackOrAny(Cfg().server)) out = Cfg().server;
  if (ctx.r6.u32) std::memcpy(base + ctx.r6.u32, &out, 4);
  // Rare (a lookup per XLSP site and session), and what a "not available" report needs.
  REXLOG_INFO("[online] XNetServerToInAddr({:08X}, svc {:08X}) -> {} (from {:08X})", ina, svc, IpStr(out),
              uint32_t(ctx.lr));
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetConnect) {
  TraceCaller("XNetConnect", uint32_t(ctx.lr));
  if (Cfg().trace)
    REXLOG_INFO("[online] XNetConnect({}) from {}", IpStr(std::byteswap(ctx.r4.u32)),
                nhl::dev::GuestCallers(16));
  (void)base;
  ctx.r3.u64 = 0;
}

// XNET_CONNECT_STATUS_CONNECTED
REX_HOOK_RAW(__imp__NetDll_XNetGetConnectStatus) {
  TraceCaller("XNetGetConnectStatus", uint32_t(ctx.lr));
  if (Cfg().trace > 1) REXLOG_INFO("[online] XNetGetConnectStatus from {:08X}", uint32_t(ctx.lr));
  (void)base;
  ctx.r3.u64 = Cfg().enabled ? 2 : 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetUnregisterInAddr) {
  (void)base;
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetGetEthernetLinkStatus) {
  NHL_SDK(NetDll_XNetGetEthernetLinkStatus);
  if (!Cfg().enabled) return CallSdk();
  ctx.r3.u64 = 0x01 | 0x02 | 0x08;  // active, 100 Mbps, full duplex
}

REX_HOOK_RAW(__imp__NetDll_XNetRandom) {
  // The SDK fills a constant 0xBB, which makes both peers' nonces/keys equal.
  if (ctx.r4.u32 && ctx.r5.u32) {
    static std::mutex m;
    static std::mt19937_64 rng{std::random_device{}()};
    std::lock_guard lock(m);
    uint8_t* p = base + ctx.r4.u32;
    for (uint32_t i = 0; i < ctx.r5.u32; ++i) p[i] = uint8_t(rng());
  }
  ctx.r3.u64 = 0;
}

// int XNetCreateKey(caller, XNKID*, XNKEY*)
REX_HOOK_RAW(__imp__NetDll_XNetCreateKey) {
  static std::mutex m;
  static std::mt19937_64 rng{std::random_device{}()};
  std::lock_guard lock(m);
  if (ctx.r4.u32) {
    uint8_t* kid = base + ctx.r4.u32;
    for (int i = 0; i < 8; ++i) kid[i] = uint8_t(rng());
    kid[0] = 0x00;  // system-link style key
  }
  if (ctx.r5.u32) {
    uint8_t* key = base + ctx.r5.u32;
    for (int i = 0; i < 16; ++i) key[i] = uint8_t(rng());
  }
  if (Cfg().trace) REXLOG_INFO("[online] XNetCreateKey");
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetRegisterKey) {
  (void)base;
  if (Cfg().trace) REXLOG_INFO("[online] XNetRegisterKey");
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetUnregisterKey) {
  (void)base;
  if (Cfg().trace) REXLOG_INFO("[online] XNetUnregisterKey");
  ctx.r3.u64 = 0;
}

// int XNetDnsLookup(caller, const char* host, WSAEVENT, XNDNS** out)
// XNDNS: be32 status @0, be32 cina @4, in_addr aina[8] @8.
REX_HOOK_RAW(__imp__NetDll_XNetDnsLookup) {
  NHL_SDK(NetDll_XNetDnsLookup);
  if (!Cfg().enabled) return CallSdk();
  const std::string host = ctx.r4.u32 ? reinterpret_cast<const char*>(base + ctx.r4.u32) : "";
  const uint32_t event = ctx.r5.u32, out = ctx.r6.u32;
  if (!out) {
    ctx.r3.u64 = 0x2726;
    return;
  }
  const uint32_t dns = GuestAlloc(8 + 4 * 8);
  uint8_t* d = base + dns;
  uint32_t ip = 0;
  const bool ea = host.size() >= 6 && host.compare(host.size() - 6, 6, "ea.com") == 0;
  if (ea) {
    ip = Cfg().server;
  } else {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
      ip = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr;
      freeaddrinfo(res);
    }
  }
  if (ip) {
    StoreBE32(d + 0, 0);
    StoreBE32(d + 4, 1);
    std::memcpy(d + 8, &ip, 4);
  } else {
    StoreBE32(d + 0, 11001);  // WSAHOST_NOT_FOUND
  }
  StoreBE32(base + out, dns);
  SignalEvent(event);
  if (Cfg().trace)
    REXLOG_INFO("[online] XNetDnsLookup('{}') -> {}", host, ip ? IpStr(ip) : "not found");
  ctx.r3.u64 = 0;
}

namespace {
// XNQOS: be32 cxnqos @0, be32 cxnqosPending @4, XNQOSINFO[] @8 (24 bytes each:
// u8 flags, u8 pad, be16 probes_xmit, be16 probes_recv, be16 data_len,
// be32 data_ptr, be16 rtt_min, be16 rtt_med, be32 up_bps, be32 down_bps).
uint32_t FakeQos(uint8_t* base, uint32_t count) {
  if (!count) count = 1;
  const uint32_t q = GuestAlloc(8 + 24 * count);
  uint8_t* p = base + q;
  StoreBE32(p + 0, count);
  StoreBE32(p + 4, 0);
  for (uint32_t i = 0; i < count; ++i) {
    uint8_t* info = p + 8 + 24 * i;
    info[0] = 0x01 | 0x02 | 0x04;  // TARGET_CONTACTED | COMPLETE | ...
    StoreBE16(info + 2, 4);
    StoreBE16(info + 4, 4);
    StoreBE16(info + 12, 10);
    StoreBE16(info + 14, 10);
    StoreBE32(info + 16, 5u << 20);
    StoreBE32(info + 20, 5u << 20);
  }
  return q;
}
}  // namespace

// int XNetQosServiceLookup(caller, DWORD flags, WSAEVENT, XNQOS** out)
REX_HOOK_RAW(__imp__NetDll_XNetQosServiceLookup) {
  NHL_SDK(NetDll_XNetQosServiceLookup);
  if (!Cfg().enabled) return CallSdk();
  const uint32_t event = ctx.r5.u32, out = ctx.r6.u32;
  if (out) StoreBE32(base + out, FakeQos(base, 1));
  SignalEvent(event);
  if (Cfg().trace) REXLOG_INFO("[online] XNetQosServiceLookup(flags {:08X})", ctx.r4.u32);
  ctx.r3.u64 = 0;
}

// int XNetQosLookup(caller, UINT cxna, XNADDR*[], XNKID*[], XNKEY*[], UINT cina,
//                   IN_ADDR[], DWORD[], UINT probes, UINT bps, DWORD flags,
//                   WSAEVENT, XNQOS**)  -- args 9..13 on the stack.
REX_HOOK_RAW(__imp__NetDll_XNetQosLookup) {
  TraceCaller("XNetQosLookup", uint32_t(ctx.lr));
  const uint32_t cxna = ctx.r4.u32, cina = ctx.r8.u32;
  const uint32_t event = StackArg(ctx, base, 11), out = StackArg(ctx, base, 12);
  if (out) StoreBE32(base + out, FakeQos(base, cxna + cina));
  SignalEvent(event);
  if (Cfg().trace) REXLOG_INFO("[online] XNetQosLookup(cxna {}, cina {})", cxna, cina);
  ctx.r3.u64 = 0;
}

// int XnpLogonGetStatus(caller, SGADDR*, DWORD*): 0 = logged on.
REX_HOOK_RAW(__imp__NetDll_XnpLogonGetStatus) {
  if (ctx.r4.u32) std::memset(base + ctx.r4.u32, 0, 32);
  if (ctx.r5.u32) StoreBE32(base + ctx.r5.u32, 0);
  ctx.r3.u64 = Cfg().enabled ? 0 : 0x80151000;  // XONLINE_E_LOGON_NOT_LOGGED_ON
  if (Cfg().trace > 1) REXLOG_INFO("[online] XnpLogonGetStatus");
}

// DWORD XNetLogonGetMachineID(QWORD*)
REX_HOOK_RAW(__imp__XNetLogonGetMachineID) {
  if (ctx.r3.u32) {
    const uint64_t id = std::byteswap(0xFA00000000000000ull | (Identity() & 0xFFFFFFFFFFFFull));
    std::memcpy(base + ctx.r3.u32, &id, 8);
  }
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__XNetLogonGetTitleID) {
  (void)base;
  ctx.r3.u64 = REX_KERNEL_STATE()->title_id();
}

// DWORD XamUserGetSigninState(user): 2 = signed in to Live.
REX_HOOK_RAW(__imp__XamUserGetSigninState) {
  FindStringOnce(base);
  NHL_SDK(XamUserGetSigninState);
  const uint32_t user = ctx.r3.u32;
  CallSdk();
  if (Cfg().enabled && (user == 0 || user == 0xFF) && ctx.r3.u32 != 0) ctx.r3.u64 = 2;
}

// DWORD XamUserCheckPrivilege(user, XPRIVILEGE_TYPE, BOOL* result): online,
// everything is allowed (the SDK denies everything).
REX_HOOK_RAW(__imp__XamUserCheckPrivilege) {
  NHL_SDK(XamUserCheckPrivilege);
  const uint32_t user = ctx.r3.u32, priv = ctx.r4.u32, out = ctx.r5.u32;
  CallSdk();
  if (Cfg().enabled && ctx.r3.u32 == 0 && out) StoreBE32(base + out, 1);
  if (Cfg().trace > 1) REXLOG_INFO("[online] XamUserCheckPrivilege(user {}, priv {})", user, priv);
}

// DWORD XamCreateEnumeratorHandle(user, app, open_msg, close_msg, extra_size,
//                                 item_count, flags, HANDLE* out)
// The SDK refuses every enumerator. Online, XTitleServerCreateEnumerator
// (XLiveBase 0x58039) is how DirtySock finds EA's XLSP site: return one
// XTITLE_SERVER_INFO {IN_ADDR, be32 flags, char info[200]} named after the
// retail site ("gos-core"), pointing at the Blaze server.
REX_HOOK_RAW(__imp__XamCreateEnumeratorHandle) {
  NHL_SDK(XamCreateEnumeratorHandle);
  const uint32_t user = ctx.r3.u32, app = ctx.r4.u32, open = ctx.r5.u32, close = ctx.r6.u32;
  const uint32_t extra = ctx.r7.u32, count = ctx.r8.u32, flags = ctx.r9.u32, out = ctx.r10.u32;
  if (!Cfg().enabled || open != 0x58039) {
    if (Cfg().trace)
      REXLOG_INFO("[online] XamCreateEnumeratorHandle(app {:X}, msg {:X}) -> SDK", app, open);
    return CallSdk();
  }
  using namespace rex::system;
  auto e = make_object<XStaticUntypedEnumerator>(REX_KERNEL_STATE(), count ? count : 1, 0xD0);
  const rex::X_STATUS st = e->Initialize(user, app, open, close, flags, extra, nullptr);
  if (XFAILED(st)) {
    ctx.r3.u64 = st;
    return;
  }
  uint8_t* item = e->AppendItem();
  std::memset(item, 0, 0xD0);
  std::memcpy(item, &Cfg().server, 4);
  std::strcpy(reinterpret_cast<char*>(item + 8), "gos-core");
  if (out) StoreBE32(base + out, e->handle());
  if (Cfg().trace)
    REXLOG_INFO("[online] XTitleServerCreateEnumerator(user {}, count {}, extra {}) -> gos-core @ {}",
                int32_t(user), count, extra, IpStr(Cfg().server));
  ctx.r3.u64 = 0;
}

// --- Datagram sockets --------------------------------------------------------
// Peer game traffic (DirtySock CommUDP / VDP) is UDP, and the SDK's UDP path
// cannot carry it: XSocket::SendTo turns the big-endian guest address into a
// byte-swapped host one, WSARecvFrom is a stub that always fails, and
// getsockname is unimplemented. Online, datagram sockets bypass the SDK and use
// their native handles; overlapped receives are completed by a watcher thread
// that signals the guest event once the socket is readable. Adapted from
// 3on3ArcadeRecomp's nhl3on3_net.cpp (MIT, startupandhold), which hit the same
// SDK gaps.
namespace {

constexpr uint32_t kWsaIoIncomplete = 996;
constexpr uint32_t kWsaIoPending = 997;
constexpr uint32_t kWsaEWouldBlock = 10035;
constexpr uint32_t kWsaEConnReset = 10054;

struct PendingRecv {
  uint32_t socket;
  SOCKET native;
  uint32_t buffer, length, from, fromlen;
  // Held, not the handle: DirtySock closes the event before the socket, and a handle looked up
  // again after that could name a new event someone else waits on.
  rex::system::object_ref<rex::system::XEvent> event;
  bool signaled = false;
  uint16_t port = 0;  // local port, for datagrams from the tunnel
};

// Datagrams the tunnel delivered, by the local port they are for.
struct TunnelPacket {
  uint32_t ip;     // sender's virtual address, network order
  uint16_t port;   // sender's port
  std::vector<uint8_t> data;
};
std::unordered_map<uint16_t, std::deque<TunnelPacket>> g_tunnel_in;  // under g_dgram_mutex

std::mutex g_dgram_mutex;
std::condition_variable g_dgram_cv;
std::unordered_set<uint32_t> g_dgram_sockets;
std::unordered_map<uint32_t, PendingRecv> g_pending_recvs;  // by guest OVERLAPPED
std::unordered_map<uint32_t, uint16_t> g_dgram_port;  // datagram socket -> its LocalPort, once known

void SetGuestError(PPCContext& ctx, uint8_t* base, uint32_t error) {
  static const PPCFn set_error = SdkImport("__imp__NetDll_WSASetLastError");
  if (!set_error) return;
  const uint64_t ret = ctx.r3.u64;
  ctx.r3.u64 = error;
  set_error(ctx, base);
  ctx.r3.u64 = ret;
}

bool IsDatagram(uint32_t socket) {
  std::lock_guard lock(g_dgram_mutex);
  return g_dgram_sockets.count(socket) != 0;
}

bool NativeHandle(uint32_t socket, SOCKET& out) {
  auto object = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XSocket>(socket);
  if (!object) return false;
  out = SOCKET(object->native_handle());
  return true;
}

bool Tunneled() { return Cfg().tunnel != INVALID_SOCKET; }
bool IsTunnelAddress(uint32_t ip) { return (ntohl(ip) >> 16) == 0x0A42; }

uint16_t LocalPort(SOCKET native) {
  if (uint16_t port; TunnelPortOf(native, port)) return port;
  sockaddr_in local{};
  int len = sizeof(local);
  return ::getsockname(native, reinterpret_cast<sockaddr*>(&local), &len) == 0 ? ntohs(local.sin_port) : 0;
}

// A datagram socket's LocalPort, kept once it has one (a bound socket keeps its port), so the
// packet paths don't ask the system each time. Under g_dgram_mutex.
uint16_t PortOf(uint32_t socket, SOCKET native) {
  if (auto it = g_dgram_port.find(socket); it != g_dgram_port.end()) return it->second;
  const uint16_t port = LocalPort(native);
  if (port) g_dgram_port[socket] = port;
  return port;
}

// Whether a datagram socket stands for `port` (one not bound yet stands for 0, as its
// LocalPort says). Under g_dgram_mutex.
bool PortInUse(uint16_t port) {
  return std::any_of(g_dgram_sockets.begin(), g_dgram_sockets.end(), [&](uint32_t socket) {
    const auto it = g_dgram_port.find(socket);
    return (it == g_dgram_port.end() ? 0 : it->second) == port;
  });
}

void NoteBound(uint32_t socket, SOCKET native) {
  std::lock_guard lock(g_dgram_mutex);
  if (!g_dgram_sockets.count(socket)) return;
  g_dgram_port.erase(socket);
  PortOf(socket, native);
}

void OnTunnelLive(const char* p, int n);

void TunnelReceive() {
  std::vector<char> buf(4096);
  for (;;) {
    const int n = ::recv(Cfg().tunnel, buf.data(), int(buf.size()), 0);
    if (n < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (n < 8 || std::memcmp(buf.data(), "NHLT", 4) != 0) continue;
    if (buf[4] == 2) {
      OnTunnelWelcome(buf.data(), n);
      continue;
    }
    if (buf[4] == 6 || buf[4] == 8 || buf[4] == 9 || buf[4] == 15) {
      OnTunnelLive(buf.data(), n);
      continue;
    }
    if (buf[4] == 11 || buf[4] == 13) {  // voice chat (online/client/social/voice.h)
      nhl::voice::OnTunnelPacket(buf.data(), n);
      continue;
    }
    if (buf[4] == 17) {  // PROBE-START: ping a player directly (online/client/network/direct_path.h)
      nhl::online::direct::OnProbeStart(buf.data(), n);
      continue;
    }
    if (n < 16 || buf[4] != 4) continue;
    uint32_t ip;
    uint16_t port, dport;
    std::memcpy(&ip, buf.data() + 8, 4);
    std::memcpy(&port, buf.data() + 12, 2);
    std::memcpy(&dport, buf.data() + 14, 2);
    DeliverTunnelDatagram(ip, port, dport, buf.data() + 16, n - 16);
  }
}

void DeliverTunnelDatagram(uint32_t ip, uint16_t port, uint16_t dport, const char* data, int n) {
  TunnelPacket packet;
  packet.ip = ip;
  packet.port = port;
  packet.data.assign(data, data + n);
  // Wake the receives waiting on this port now, as WatchPendingRecvs would after its
  // select (up to 5 ms later). It still catches a receive posted after this.
  std::vector<rex::system::object_ref<rex::system::XEvent>> events;
  {
    std::lock_guard lock(g_dgram_mutex);
    // Only for a port a socket stands for: a queue nobody reads (any port someone on the tunnel
    // names, a closed game's late packets) would be kept for good, or read by the next game.
    if (!PortInUse(dport)) return;
    auto& queue = g_tunnel_in[dport];
    if (queue.size() < 512) queue.push_back(std::move(packet));
    for (auto& [overlapped, op] : g_pending_recvs) {
      if (!op.signaled && op.port && op.port == dport) {
        op.signaled = true;
        if (op.event) events.push_back(op.event);
      }
    }
  }
  for (const auto& event : events) event->Set(0, false);
}

void StartTunnelReceiver() {
  static std::once_flag once;
  if (Tunneled()) std::call_once(once, [] { std::thread(TunnelReceive).detach(); });
}

bool TunnelPending(uint16_t port) {
  auto it = g_tunnel_in.find(port);
  return it != g_tunnel_in.end() && !it->second.empty();
}

// --- Friends and invites -------------------------------------------------------
// Live's friends list and game invites, served by the match server through the
// game tunnel (online/matchserver, Tunnel: kinds 5-9), which knows the account
// behind each XUID and who is in the game right now.
//
// XFriendsCreateEnumerator is XMsgInProcessCall(XLIVEBASE 0xFC, 0x58020, work
// buffer, args); the SDK fails it, so the game said "your friends list is
// empty". The args block (the game's XOnline marshaller, sub_830D7330) holds
// 16-byte entries {u32 kind, pad, u64 value} whose values are the addresses of
// user index, starting index, count, then pcbBuffer and phEnum themselves.
// Items are XONLINE_FRIEND, 0xC4 bytes (the game sizes its buffer 100 * 196).
constexpr uint32_t kXLiveBase = 0xFC;
constexpr uint32_t kFriendsEnumerate = 0x58020;
constexpr size_t kFriendSize = 0xC4;
constexpr uint32_t kTitleId = 0x454109EC;
constexpr uint32_t kFriendOnline = 0x1, kFriendPlaying = 0x2, kFriendJoinable = 0x10;
constexpr uint32_t kNotifyInviteAccepted = 0x02000002;  // XN_LIVE_INVITE_ACCEPTED
constexpr size_t kSessionInfoSize = 60;                 // XSESSION_INFO

struct Friend {
  uint64_t xuid = 0;
  std::string name;  // also the gamertag
  bool online = false;
};

struct Invite {
  uint32_t id = 0;
  uint64_t from = 0;
  std::string name;
  std::vector<uint8_t> info;  // the inviter's XSESSION_INFO
  std::string what;           // "a Team Play lobby" (the server: the inviter's mode), or ""
  // A GM Connected invite (tunnel kind 15, the inviter's Invite Friends message): nothing to
  // join from here; the league is joined from GM Connected > Search Leagues.
  bool league = false;
};

std::mutex g_live_mutex;
std::condition_variable g_live_cv;
std::vector<Friend> g_friends;            // the last list the server sent
uint32_t g_friends_nonce = 0;             // ... in answer to this request
std::deque<Invite> g_invites;             // received, waiting for an answer
std::optional<Invite> g_accepted;         // for XInviteGetAcceptedInfo
std::unordered_map<uint64_t, uint32_t> g_last_invite_id;  // sender -> the id of its last invite
std::unordered_map<uint32_t, uint8_t> g_invite_acks;
std::unordered_map<uint32_t, std::vector<uint8_t>> g_sessions;  // guest session -> XSESSION_INFO
uint32_t g_presence_session = 0;

// Friend games (nhl::online::InFriendGame).
constexpr auto kFriendInviteWindow = std::chrono::minutes(3);
std::atomic<bool> g_in_game{false}, g_friend_game{false};
std::atomic<bool> g_flash_on_setup{false};
std::optional<std::chrono::steady_clock::time_point> g_friend_invite_at;  // under g_live_mutex

// An invite was sent or accepted: the game this console is in is with a friend,
// or else the next one it joins.
void MarkFriendGame() {
  std::lock_guard lock(g_live_mutex);
  if (g_in_game.load()) {
    if (!g_friend_game.exchange(true)) REXLOG_INFO("[online] playing a friend");
  } else {
    g_friend_invite_at = std::chrono::steady_clock::now();
  }
}

// Same derivation as profile.cpp's signed-in XUID (and the server's xuid_for).
uint64_t XuidForName(std::string name) {
  name.resize(std::min<size_t>(name.size(), 15));
  uint32_t h = 2166136261u;
  for (char ch : name) h = (h ^ uint8_t(std::tolower(uint8_t(ch)))) * 16777619u;
  return 0x0009000000000000ull | h;
}

void TunnelSend(uint8_t kind, const void* body, size_t len) {
  std::vector<char> packet(8 + len);
  std::memcpy(packet.data(), "NHLT", 4);
  packet[4] = char(kind);
  if (len) std::memcpy(packet.data() + 8, body, len);
  ::send(Cfg().tunnel, packet.data(), int(packet.size()), 0);
}

// A game or league invite arrived (under g_live_mutex). The sender repeats one until the server
// acks it: each shows once. Only a sender's newest invite waits for an answer, and at most
// kMaxInvites in all: new ids from one sender can't stack prompts that hold the menus' pad.
constexpr size_t kMaxInvites = 8;
void QueueInvite(Invite inv) {
  const auto [last, first] = g_last_invite_id.try_emplace(inv.from, inv.id);
  if (!first && last->second == inv.id) return;
  last->second = inv.id;
  REXLOG_INFO("[online] {} invited you{}{}", inv.name, inv.what.empty() ? "" : " to ", inv.what);
  const auto same = std::find_if(g_invites.begin(), g_invites.end(),
                                 [&](const Invite& o) { return o.from == inv.from && o.league == inv.league; });
  if (same != g_invites.end())
    *same = std::move(inv);
  else if (g_invites.size() < kMaxInvites)
    g_invites.push_back(std::move(inv));
}

// Tunnel kinds 6, 8, 9 and 15 (TunnelReceive hands them here).
void OnTunnelLive(const char* p, int n) {
  const uint8_t kind = uint8_t(p[4]);
  std::lock_guard lock(g_live_mutex);
  if (kind == 6 && n >= 13) {
    std::vector<Friend> list;
    const int count = uint8_t(p[12]);
    for (int i = 0; i < count && 13 + (i + 1) * 25 <= n; ++i) {
      const char* e = p + 13 + i * 25;
      Friend f;
      std::memcpy(&f.xuid, e, 8);
      f.online = (e[8] & 1) != 0;
      f.name.assign(e + 9, strnlen(e + 9, 16));
      list.push_back(std::move(f));
    }
    g_friends = std::move(list);
    std::memcpy(&g_friends_nonce, p + 8, 4);
  } else if (kind == 8 && n >= 37) {
    Invite inv;
    std::memcpy(&inv.id, p + 8, 4);
    std::memcpy(&inv.from, p + 12, 8);
    inv.name.assign(p + 20, strnlen(p + 20, 16));
    const int len = std::min(uint8_t(p[36]), uint8_t(n - 37));
    inv.info.assign(p + 37, p + 37 + len);
    // Then what it's to (servers before that send nothing more).
    if (const int at = 37 + len; at < n) {
      const int what = std::min(uint8_t(p[at]), uint8_t(n - at - 1));
      for (int i = 0; i < what; ++i) {
        const char ch = p[at + 1 + i];
        if (ch >= 32 && ch < 127) inv.what += ch;
      }
    }
    QueueInvite(std::move(inv));
  } else if (kind == 9 && n >= 13) {
    uint32_t id;
    std::memcpy(&id, p + 8, 4);
    // Acks of invites and messages this game sent; their senders wait 3.5 s at most.
    if (g_invite_acks.size() >= 256) g_invite_acks.clear();
    g_invite_acks[id] = uint8_t(p[12]);
  } else if (kind == 15 && n >= 38) {
    // A message from a friend or league mate: GM Connected's Invite Friends.
    Invite inv;
    inv.league = true;
    std::memcpy(&inv.id, p + 8, 4);
    std::memcpy(&inv.from, p + 12, 8);
    inv.name.assign(p + 20, strnlen(p + 20, 16));
    uint16_t len;
    std::memcpy(&len, p + 36, 2);
    len = uint16_t(std::min<int>(len, n - 38));
    std::string league;
    if (const int at = 38 + len; at < n) {
      const int m = std::min(uint8_t(p[at]), uint8_t(n - at - 1));
      league.assign(p + at + 1, p + at + 1 + m);
    }
    inv.what = league.empty() ? "their GM Connected league" : "their GM Connected league " + league;
    QueueInvite(std::move(inv));
  }
  g_live_cv.notify_all();
}

// Dev/test override: NHL_ONLINE_FRIENDS=Name1,Name2 (all shown online).
std::vector<Friend> FriendList() {
  StartTunnelReceiver();  // invites arrive through it, whichever list is shown
  if (const char* env = std::getenv("NHL_ONLINE_FRIENDS"); env && *env) {
    std::vector<Friend> out;
    std::string list = env;
    for (size_t at = 0; at < list.size();) {
      size_t comma = list.find(',', at);
      if (comma == std::string::npos) comma = list.size();
      if (comma > at) out.push_back({XuidForName(list.substr(at, comma - at)), list.substr(at, comma - at), true});
      at = comma + 1;
    }
    return out;
  }
  if (!Tunneled()) return {};
  const uint32_t nonce = std::random_device{}() | 1;
  TunnelSend(5, &nonce, 4);
  std::unique_lock lock(g_live_mutex);
  if (!g_live_cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return g_friends_nonce == nonce; }))
    REXLOG_WARN("[online] the server did not send the friends list; showing the last one");
  return g_friends;
}

void WriteFriend(uint8_t* item, const Friend& f) {
  std::memset(item, 0, kFriendSize);
  StoreBE64(item + 0x00, f.xuid);
  std::memcpy(item + 0x08, f.name.data(), std::min<size_t>(f.name.size(), 15));
  StoreBE32(item + 0x18, f.online ? kFriendOnline | kFriendPlaying | kFriendJoinable : 0);
  StoreBE32(item + 0x24, f.online ? kTitleId : 0);
  static const char presence[] = "Playing RinkSide";
  if (f.online) {
    StoreBE32(item + 0x40, uint32_t(sizeof(presence)));
    for (size_t i = 0; i < sizeof(presence); ++i) StoreBE16(item + 0x44 + i * 2, uint8_t(presence[i]));
  }
}

uint32_t ArgAddress(uint8_t* base, uint32_t args, int index) {
  return uint32_t(LoadBE64(base + args + index * 16 + 8));
}

REX_HOOK_RAW(__imp__XMsgInProcessCall) {
  NHL_SDK(XMsgInProcessCall);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  if (!Cfg().enabled || a[0] != kXLiveBase || a[1] != kFriendsEnumerate || !a[3]) {
    CallSdk();
    if (Cfg().trace >= (a[0] == kXLiveBase ? 1 : 2)) TraceCall("XMsgInProcessCall", a, ctx.r3.u32);
    return;
  }
  const uint32_t args = a[3];
  const uint32_t user = LoadBE32(base + ArgAddress(base, args, 0));
  const uint32_t start = LoadBE32(base + ArgAddress(base, args, 1));
  const uint32_t count = LoadBE32(base + ArgAddress(base, args, 2));
  const uint32_t size_out = ArgAddress(base, args, 3), handle_out = ArgAddress(base, args, 4);
  // This is the guest's thread: once a list has come, show it and ask for a fresh one for next
  // time instead of waiting for the server (FriendList); only the first call waits.
  std::vector<Friend> friends;
  bool cached = false;
  {
    std::lock_guard lock(g_live_mutex);
    if (g_friends_nonce) {
      friends = g_friends;
      cached = true;
    }
  }
  if (cached) {
    const uint32_t nonce = std::random_device{}() | 1;
    TunnelSend(5, &nonce, 4);
  } else {
    friends = FriendList();
  }
  using namespace rex::system;
  auto e = make_object<XStaticUntypedEnumerator>(REX_KERNEL_STATE(), count ? count : 1, kFriendSize);
  const rex::X_STATUS st = e->Initialize(user, kXLiveBase, kFriendsEnumerate, 0, 0, 0, nullptr);
  if (XFAILED(st)) {
    ctx.r3.u64 = st;
    return;
  }
  for (size_t i = start; i < friends.size() && i - start < count; ++i) WriteFriend(e->AppendItem(), friends[i]);
  if (size_out) StoreBE32(base + size_out, uint32_t(count * kFriendSize));
  if (handle_out) StoreBE32(base + handle_out, e->handle());
  if (Cfg().trace)
    REXLOG_INFO("[online] XFriendsCreateEnumerator(user {}, start {}, count {}) -> {} friends", user, start,
                count, e->item_count());
  ctx.r3.u64 = 0;
}

// XSessionCreate / XSessionDelete (XGI 0xFB, 0xB0010 / 0xB0011): the SDK
// creates nothing, so a hosted session has no XSESSION_INFO. A host's gets one
// here (a new online-peer XNKID, this console's XNADDR, a key), which is what
// an invite to it carries.
constexpr uint32_t kSessionCreate = 0xB0010, kSessionDelete = 0xB0011;
constexpr uint32_t kSessionHost = 0x1, kSessionPresence = 0x2;

void OnSessionRequest(uint8_t* base, uint32_t msg, uint32_t buffer) {
  if ((msg != kSessionCreate && msg != kSessionDelete) || !buffer) return;
  const uint32_t session = LoadBE32(base + buffer);
  std::lock_guard lock(g_live_mutex);
  if (msg == kSessionDelete) {
    g_sessions.erase(session);
    if (g_presence_session == session) g_presence_session = 0;
    return;
  }
  const uint32_t flags = LoadBE32(base + buffer + 4), info = LoadBE32(base + buffer + 20);
  const uint32_t nonce = LoadBE32(base + buffer + 24);
  if (flags & kSessionHost) g_resolved_peer.store(0);  // hosting: the joiner is learned as it speaks
  if (!info) return;
  uint8_t* x = base + info;
  static const uint8_t zero[8] = {};
  if ((flags & kSessionHost) && std::memcmp(x, zero, 8) == 0) {
    std::random_device rd;
    for (int i = 0; i < 8; ++i) x[i] = uint8_t(rd());
    x[0] = uint8_t((x[0] & 0x1F) | 0x80);  // XNET_XNKID_ONLINE_PEER
    FillXnAddr(x + 8);
    for (int i = 44; i < 60; ++i) x[i] = uint8_t(rd());
    if (nonce) StoreBE64(base + nonce, (uint64_t(rd()) << 32) | rd());
  }
  g_sessions[session].assign(x, x + kSessionInfoSize);
  if ((flags & kSessionPresence) || !g_presence_session) g_presence_session = session;
  if (Cfg().trace)
    REXLOG_INFO("[online] XSessionCreate(flags {:X}) session {:02X}{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}",
                flags, x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7]);
}

// XInviteSend(user, count, const XUID* invitees, const WCHAR* text, XOVERLAPPED*):
// the game's wrapper marshals it for Live; the server delivers it instead (the
// game shows the invited player's answer through the session, not this call).
// DirtySock ProtoTunnel's send (r3 module, r4 tunnel: remote client id +0, remote
// address +4, port +44). An Online Team Play / EASHL host sends its packets to the
// XLSP relay address, the Blaze server, whatever +4 says (FFFFFFFF until a client is
// heard from); SendDatagram sends each to the client the tunnel is for (PeerFor).
REX_EXTERN(__imp__sub_82595A78);
extern "C" REX_FUNC(sub_82595A78) {
  const uint32_t tunnel = ctx.r4.u32;
  const uint32_t remote = tunnel ? LoadBE32(base + tunnel + 4) : 0;
  t_tunnel_client = tunnel ? LoadBE32(base + tunnel) : 0;
  if (Cfg().trace && tunnel) {
    static std::set<uint32_t> seen;
    static std::mutex m;
    std::lock_guard lock(m);
    if (seen.insert(tunnel).second)
      REXLOG_INFO("[online] tunnel {:08X}: client {:08X} at {}", tunnel, LoadBE32(base + tunnel), IpStr(std::byteswap(remote)));
  }
  __imp__sub_82595A78(ctx, base);
  t_tunnel_client = 0;
}

// ProtoTunnel's buffering of one packet before encryption (r4 tunnel, r5 data, r6
// length, r7 the tunnel port: one per virtual connection). NHL_TUNNEL_DUMP=1 logs the
// first packets of each, to see which connection a game's traffic goes quiet on.
REX_EXTERN(__imp__sub_82595D48);
extern "C" REX_FUNC(sub_82595D48) {
  static const bool dump = [] {
    const char* v = std::getenv("NHL_TUNNEL_DUMP");
    return v && *v && *v != '0';
  }();
  if (dump && ctx.r4.u32 && ctx.r5.u32) {
    static std::atomic<uint32_t> logged{0};
    if (++logged <= 4000) {
      const uint32_t length = ctx.r6.u32;
      std::string hex;
      for (uint32_t i = 0; i < std::min<uint32_t>(length, 256); ++i) {
        const uint8_t c = base[ctx.r5.u32 + i];
        hex += i < 8 || length <= 90 ? fmt::format("{:02x}", c) : std::string(1, c >= 32 && c < 127 ? char(c) : '.');
      }
      REXLOG_INFO("[tunnel-tx] client {:08X} port {} len {} {}", LoadBE32(base + ctx.r4.u32), ctx.r7.u32, length, hex);
    }
  }
  __imp__sub_82595D48(ctx, base);
}

// The invite picker (XamShowFriendsUI below): its list and each friend's invite
// (nhl::online::InviteFriend::invite), under g_live_mutex.
std::atomic<bool> g_picker_open{false};
bool g_picker_loaded = false;
std::vector<Friend> g_picker_friends;
struct PickerInvite {
  int state = 0;
  uint32_t id = 0;  // the invite it shows (an older one's answer is not this one's)
};
std::unordered_map<uint64_t, PickerInvite> g_picker_invites;

// The picker's invite to a friend has an answer.
void SetPickerInvite(uint64_t to, uint32_t id, int state) {
  if (auto it = g_picker_invites.find(to); it != g_picker_invites.end() && it->second.id == id)
    it->second.state = state;
}

// Sends a friend an invite to this console's presence session through the server.
void SendInvite(uint64_t to, uint32_t id = std::random_device{}()) {
  std::vector<uint8_t> info(kSessionInfoSize, 0);
  {
    std::lock_guard lock(g_live_mutex);
    if (auto it = g_sessions.find(g_presence_session); it != g_sessions.end()) info = it->second;
  }
  std::vector<char> body(13 + info.size());
  std::memcpy(body.data(), &id, 4);
  std::memcpy(body.data() + 4, &to, 8);
  body[12] = char(info.size());
  std::memcpy(body.data() + 13, info.data(), info.size());
  // Datagrams can be lost: repeat until the server answers.
  std::thread([id, to, body = std::move(body)] {
    for (int attempt = 0; attempt < 5; ++attempt) {
      TunnelSend(7, body.data(), body.size());
      std::unique_lock lock(g_live_mutex);
      if (g_live_cv.wait_for(lock, std::chrono::milliseconds(700), [&] { return g_invite_acks.count(id) != 0; })) {
        static const char* const kStatus[] = {"delivered", "not in the game", "not a friend"};
        const uint8_t status = g_invite_acks[id];
        REXLOG_INFO("[online] invite to {:016X}: {}", to, status < 3 ? kStatus[status] : "refused");
        SetPickerInvite(to, id, status == 0 ? 2 : 3);
        return;
      }
    }
    REXLOG_WARN("[online] invite to {:016X}: no answer from the server", to);
    std::lock_guard lock(g_live_mutex);
    SetPickerInvite(to, id, 4);
  }).detach();
}

// Sends a friend a message through the server (tunnel kind 14), as the Guide's message
// composer would: GM Connected's Invite Friends ("join my league ...").
void SendMessageTo(uint64_t to, std::string text, uint32_t id = std::random_device{}()) {
  if (text.size() > 1000) text.resize(1000);
  std::vector<char> body(14 + text.size());
  std::memcpy(body.data(), &id, 4);
  std::memcpy(body.data() + 4, &to, 8);
  const uint16_t len = uint16_t(text.size());
  std::memcpy(body.data() + 12, &len, 2);
  std::memcpy(body.data() + 14, text.data(), text.size());
  std::thread([id, to, body = std::move(body)] {
    for (int attempt = 0; attempt < 5; ++attempt) {
      TunnelSend(14, body.data(), body.size());
      std::unique_lock lock(g_live_mutex);
      if (g_live_cv.wait_for(lock, std::chrono::milliseconds(700), [&] { return g_invite_acks.count(id) != 0; })) {
        static const char* const kStatus[] = {"delivered", "kept (not in the game now)", "not a friend"};
        const uint8_t status = g_invite_acks[id];
        REXLOG_INFO("[online] message to {:016X}: {}", to, status < 3 ? kStatus[status] : "refused");
        return;
      }
    }
    REXLOG_WARN("[online] message to {:016X}: no answer from the server", to);
  }).detach();
}

// DWORD XamShowMessageComposeUI(user, const XUID* recipients, count, LPCWSTR text): the
// Guide's message composer (an SDK stub). GM Connected's Invite Friends sends the chosen
// friend "join my league" with it; the server delivers it (the friend's game shows it as a
// GM Connected invite) and lets the friend into the league.
REX_HOOK_RAW(__imp__XamShowMessageComposeUI) {
  NHL_SDK(XamShowMessageComposeUI);
  const uint32_t count = ctx.r5.u32, xuids = ctx.r4.u32, wtext = ctx.r6.u32;
  if (Cfg().trace)
    REXLOG_INFO("[online] XamShowMessageComposeUI(user {}, recipients {:08X} x{}, text {:08X}, r7 {:08X}, r8 {:08X})",
                ctx.r3.u32, xuids, count, wtext, ctx.r7.u32, ctx.r8.u32);
  if (!Cfg().enabled || !Tunneled() || !xuids || !count || count > 100) {
    CallSdk();
    return;
  }
  StartTunnelReceiver();
  std::string text;
  for (uint32_t i = 0; wtext && i < 1000; ++i) {
    const uint16_t c = uint16_t(base[wtext + i * 2] << 8 | base[wtext + i * 2 + 1]);
    if (!c) break;
    if (c < 0x80) {
      text += char(c);
    } else if (c < 0x800) {
      text += char(0xC0 | (c >> 6));
      text += char(0x80 | (c & 0x3F));
    } else {
      text += char(0xE0 | (c >> 12));
      text += char(0x80 | ((c >> 6) & 0x3F));
      text += char(0x80 | (c & 0x3F));
    }
  }
  for (uint32_t i = 0; i < count; ++i) SendMessageTo(LoadBE64(base + xuids + i * 8), text);
  REXLOG_INFO("[online] message to {} player(s): {}", count, text);
  ctx.r3.u64 = 0;
}

REX_EXTERN(__imp__sub_830D75F0);
extern "C" REX_FUNC(sub_830D75F0) {
  if (!Cfg().enabled || !Tunneled()) return __imp__sub_830D75F0(ctx, base);
  StartTunnelReceiver();
  const uint32_t count = ctx.r4.u32, xuids = ctx.r5.u32, overlapped = ctx.r7.u32;
  for (uint32_t i = 0; i < count && xuids; ++i) SendInvite(LoadBE64(base + xuids + i * 8));
  if (count) MarkFriendGame();
  if (Cfg().trace) REXLOG_INFO("[online] XInviteSend({} players)", count);
  if (overlapped) {
    REX_KERNEL_STATE()->CompleteOverlappedImmediate(overlapped, 0);
    ctx.r3.u64 = 997;  // ERROR_IO_PENDING, as the wrapper returns
  } else {
    ctx.r3.u64 = 0;
  }
}

// XInviteGetAcceptedInfo(user, XINVITE_INFO*): xuidInvitee @0, xuidInviter @8,
// dwTitleID @16, XSESSION_INFO hostInfo @20, fFromGameInvite @80.
REX_EXTERN(__imp__sub_830D74C0);
extern "C" REX_FUNC(sub_830D74C0) {
  std::optional<Invite> accepted;
  {
    std::lock_guard lock(g_live_mutex);
    accepted = g_accepted;
  }
  if (!Cfg().enabled || !accepted || !ctx.r4.u32) return __imp__sub_830D74C0(ctx, base);
  uint8_t* x = base + ctx.r4.u32;
  std::memset(x, 0, 84);
  StoreBE64(x + 0, XuidForName(nhl::online::ProfileIdName()));
  StoreBE64(x + 8, accepted->from);
  StoreBE32(x + 16, kTitleId);
  std::memcpy(x + 20, accepted->info.data(), std::min(accepted->info.size(), kSessionInfoSize));
  StoreBE32(x + 80, 1);
  if (Cfg().trace) REXLOG_INFO("[online] XInviteGetAcceptedInfo -> invite from {}", accepted->name);
  ctx.r3.u64 = 0;
}

// DWORD XamShowFriendsUI(user): Online Team Play's "Invite Friends" opens the
// Guide's friends list to invite from; the SDK has no Guide, so the overlay shows
// the friends instead (nhl::online::InvitePickerOpen) and invites the chosen ones
// to the presence session, as XInviteSend does. The game also calls it by itself
// about a second after any lobby is made; only a call within a second of the right
// stick reaching the game (NoteInviteButton) opens the list, any other does
// nothing, as before.
constexpr int64_t kInviteButtonWindowMs = 1000;
std::atomic<int64_t> g_invite_button_at{INT64_MIN / 2};  // steady_clock ms

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}

void OpenInvitePicker() {
  StartTunnelReceiver();
  if (!g_picker_open.exchange(true)) {
    {
      std::lock_guard lock(g_live_mutex);
      g_picker_loaded = false;
      g_picker_invites.clear();
    }
    REXLOG_INFO("[online] invite friends");
    // FriendList waits for the server's answer: not on the guest's thread.
    std::thread([] {
      std::vector<Friend> list = FriendList();
      std::stable_partition(list.begin(), list.end(), [](const Friend& f) { return f.online; });
      std::lock_guard lock(g_live_mutex);
      g_picker_friends = std::move(list);
      g_picker_loaded = true;
    }).detach();
  }
}

REX_HOOK_RAW(__imp__XamShowFriendsUI) {
  NHL_SDK(XamShowFriendsUI);
  CallSdk();  // a stub: nothing shows
  if (!Cfg().enabled || !Tunneled()) return;
  if (NowMs() - g_invite_button_at.load(std::memory_order_relaxed) <= kInviteButtonWindowMs) OpenInvitePicker();
  ctx.r3.u64 = 0;
}

}  // namespace

namespace nhl::online {

bool PendingInvite(std::string* from, std::string* what, bool* league) {
  std::lock_guard lock(g_live_mutex);
  if (g_invites.empty()) return false;
  if (from) *from = g_invites.front().name;
  if (what) *what = g_invites.front().what;
  if (league) *league = g_invites.front().league;
  return true;
}

void AnswerInvite(bool accept) {
  std::optional<Invite> chosen;
  {
    std::lock_guard lock(g_live_mutex);
    if (g_invites.empty()) return;
    chosen = std::move(g_invites.front());
    g_invites.pop_front();
    if (accept && !chosen->league) g_accepted = chosen;
  }
  REXLOG_INFO("[online] invite from {} {}", chosen->name, accept ? "accepted" : "declined");
  if (accept && !chosen->league) {  // a league invite has no game to join
    MarkFriendGame();
    REX_KERNEL_STATE()->BroadcastNotification(kNotifyInviteAccepted, 0);
  }
}

void AcceptGameInvite(uint32_t game_id) {
  // The stock accepted-invite join names the inviter, not the game (JoinGame with no game id and
  // mUser = xuidInviter, run watch-2), so the inviter is a tag Blaze reads as the game id
  // (online/blazeserver GameManager.cs FindByInviter). The session info stays as the old way had
  // it: both XNKID halves carry the id, big-endian.
  constexpr uint64_t kGameIdInviterTag = 0x52535750ull << 32;  // "RSWP": no real XUID starts so
  Invite invite;
  invite.name = "spectate";
  invite.from = kGameIdInviterTag | game_id;
  invite.info.assign(kSessionInfoSize, 0);
  for (int half = 0; half < 2; ++half)
    for (int i = 0; i < 4; ++i) invite.info[half * 4 + i] = uint8_t(game_id >> (24 - 8 * i));
  {
    std::lock_guard lock(g_live_mutex);
    g_accepted = invite;
  }
  REXLOG_INFO("[online] joining game {:08X} from outside the game (accepted invite)", game_id);
  REX_KERNEL_STATE()->BroadcastNotification(kNotifyInviteAccepted, 0);
}

bool InvitePickerOpen() { return g_picker_open.load(std::memory_order_relaxed); }

void NoteInviteButton() { g_invite_button_at.store(NowMs(), std::memory_order_relaxed); }

bool InvitePickerFriends(std::vector<InviteFriend>* out) {
  std::lock_guard lock(g_live_mutex);
  out->clear();
  if (!g_picker_loaded) return false;
  for (const Friend& f : g_picker_friends) {
    const auto it = g_picker_invites.find(f.xuid);
    out->push_back({f.xuid, f.name, f.online, it != g_picker_invites.end() ? it->second.state : 0});
  }
  return true;
}

void InviteToGame(uint64_t xuid) {
  const uint32_t id = std::random_device{}();
  {
    std::lock_guard lock(g_live_mutex);
    PickerInvite& invite = g_picker_invites[xuid];
    if (invite.state == 1) return;  // already on its way
    invite = {1, id};
  }
  SendInvite(xuid, id);
  MarkFriendGame();
}

void CloseInvitePicker() { g_picker_open.store(false); }

bool LeftStickInvites() {
  // Only on an online game-setup screen: not the menus, a loading screen or a match.
  return Cfg().enabled && Tunneled() && g_in_inviteable_game_setup.load(std::memory_order_relaxed) &&
         !nhl::frame_pacing::InGameplay();
}

bool HasInviteSession() {
  std::lock_guard lock(g_live_mutex);
  return g_presence_session != 0 && g_sessions.count(g_presence_session) != 0;
}

void OpenInvites() { OpenInvitePicker(); }

bool InFriendGame() { return Cfg().enabled && g_friend_game.load(); }

int ServerPingMs() {
  if (!Cfg().enabled || !Tunneled()) return -1;
  StartTunnelReceiver();  // the answers are read there
  const int64_t last = g_ping_reply_us.load();
  // Three missed answers in a row: the server isn't answering right now.
  if (last == 0 || PingNowUs() - last > 7'000'000) return -2;
  return g_ping_ms.load();
}

int CounterPingMs() {
  const int server = ServerPingMs();
  if (server == -1) return -1;
  const int peer = nhl::online::direct::PeerPingMs();
  return peer >= 0 ? peer : server;
}

bool VoiceTunnel() {
  if (!Cfg().enabled || !Tunneled()) return false;
  StartTunnelReceiver();  // voice and its roster arrive there
  return true;
}

void VoiceSend(uint8_t kind, const void* body, size_t len) {
  if (Cfg().enabled && Tunneled()) TunnelSend(kind, body, len);
}

bool InOnlineGame() { return g_in_game.load(std::memory_order_relaxed); }

void SetInGame(bool in_game) {
  std::lock_guard lock(g_live_mutex);
  if (g_in_game.exchange(in_game) == in_game) return;
  g_flash_on_setup.store(in_game, std::memory_order_relaxed);
  if (!in_game) {
    if (g_friend_game.exchange(false)) REXLOG_INFO("[online] left the friend game");
    g_resolved_peer.store(0);
    // The first packets kept to find tunnel clients (PeerFor) are this game's; the clients
    // already found stay in g_peer_of_client.
    std::lock_guard peers(g_peer_mutex);
    g_first_packets.clear();
    return;
  }
  const auto invited = std::exchange(g_friend_invite_at, std::nullopt);
  if (invited && std::chrono::steady_clock::now() - *invited < kFriendInviteWindow) {
    g_friend_game = true;
    REXLOG_INFO("[online] playing a friend");
  }
}

}  // namespace nhl::online

namespace {

bool Readable(SOCKET native) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(native, &set);
  timeval timeout{};
  return ::select(0, &set, nullptr, nullptr, &timeout) > 0;
}

// Logs the first few datagrams per socket and direction, then every
// power-of-two count.
void CountDatagram(const char* what, uint32_t socket, uint32_t ip, uint16_t port, int length) {
  if (!Cfg().trace) return;
  static std::mutex mutex;
  static std::unordered_map<uint64_t, uint32_t> counts;
  uint32_t n;
  {
    std::lock_guard lock(mutex);
    // Per socket, direction and remote address: each peer of a 3+ player game is counted apart.
    n = ++counts[(uint64_t(socket) << 49) ^ (uint64_t(ip) << 17) ^ (uint64_t(port) << 1) ^ (what[0] == 'r')];
    // Once a second: the packets and bytes each way per address, to see a link go quiet.
    static std::map<std::pair<std::string, uint32_t>, std::pair<uint32_t, uint64_t>> second;
    static auto since = std::chrono::steady_clock::now();
    auto& [packets, bytes] = second[{what, ip}];
    ++packets;
    bytes += uint64_t(std::max(length, 0));
    if (const auto now = std::chrono::steady_clock::now(); now - since >= std::chrono::seconds(1)) {
      std::string line;
      for (const auto& [key, value] : second)
        line += fmt::format(" | {} {} {}p {}B", key.first, IpStr(key.second), value.first, value.second);
      REXLOG_INFO("[udp-rate]{}", line);
      second.clear();
      since = now;
    }
  }
  if (Cfg().trace && (n <= 8 || (n & (n - 1)) == 0))
    REXLOG_INFO("[udp] {} {:08X} #{} {} {}:{} len {}", what, socket, n,
                what[0] == 'r' ? "from" : "to", IpStr(ip), port, length);
}

// Guest XSOCKADDR_IN: be16 family, be16 port, IN_ADDR (network order).
void StoreFrom(uint8_t* base, uint32_t from, uint32_t fromlen, const sockaddr_in& addr) {
  if (from) {
    uint8_t* sa = base + from;
    StoreBE16(sa, AF_INET);
    std::memcpy(sa + 2, &addr.sin_port, 2);
    std::memcpy(sa + 4, &addr.sin_addr, 4);
    std::memset(sa + 8, 0, 8);
  }
  if (fromlen) StoreBE32(base + fromlen, 16);
}

// One pending datagram without blocking; the length, or -1 with `error` set.
int ReceiveDatagram(uint8_t* base, uint32_t socket, SOCKET native, uint32_t buffer, uint32_t length,
                    uint32_t from, uint32_t fromlen, uint32_t& error) {
  if (Tunneled()) {
    TunnelPacket packet;
    bool have = false;
    {
      std::lock_guard lock(g_dgram_mutex);
      auto it = g_tunnel_in.find(PortOf(socket, native));
      if (it != g_tunnel_in.end() && !it->second.empty()) {
        packet = std::move(it->second.front());
        it->second.pop_front();
        have = true;
      }
    }
    if (have) {
      const int n = int(std::min<size_t>(length, packet.data.size()));
      std::memcpy(base + buffer, packet.data.data(), size_t(n));
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(packet.port);
      addr.sin_addr.s_addr = packet.ip;
      CountDatagram("recv", socket, packet.ip, packet.port, n);
      LearnPeer(packet.data.data(), int(packet.data.size()), packet.ip);
      StoreFrom(base, from, fromlen, addr);
      return n;
    }
  }
  for (;;) {
    if (!Readable(native)) {
      error = kWsaEWouldBlock;
      return -1;
    }
    sockaddr_in addr{};
    int addr_len = sizeof(addr);
    const int n = ::recvfrom(native, reinterpret_cast<char*>(base + buffer), int(length), 0,
                             reinterpret_cast<sockaddr*>(&addr), &addr_len);
    if (n < 0) {
      error = uint32_t(WSAGetLastError());
      // An ICMP port-unreachable from an earlier send, not a receive failure.
      if (error == kWsaEConnReset) continue;
      return -1;
    }
    CountDatagram("recv", socket, addr.sin_addr.s_addr, ntohs(addr.sin_port), n);
    // The host never resolves the joiner's XNADDR, so learn the peer from
    // player traffic (SendDatagram's XLSP redirect needs it).
    LearnPeer(base + buffer, n, addr.sin_addr.s_addr);
    StoreFrom(base, from, fromlen, addr);
    return n;
  }
}

int SendDatagram(uint8_t* base, uint32_t socket, SOCKET native, const uint8_t* data, uint32_t length,
                 uint32_t to) {
  const uint8_t* sa = base + to;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  std::memcpy(&addr.sin_port, sa + 2, 2);
  std::memcpy(&addr.sin_addr, sa + 4, 4);
  // DirtySock reaches its peer through the XLSP mapping (XNetServerToInAddr),
  // so the address on the wire is the Blaze server's (127.0.0.1 with a local
  // server), not the peer's: game traffic goes to the actual peer instead (the
  // server has no game port). Copies sharing one PC live on their own loopback
  // address, so 127.0.0.1 is never a peer either.
  const uint32_t loopback = htonl(INADDR_LOOPBACK), peer = g_last_peer.load();
  const uint32_t dest = addr.sin_addr.s_addr;
  // Ports 17500-17999 are the server's own: QoS and the Online Team Play dedicated
  // servers (ZamboniGameServerProvider), which really are on the server.
  const uint16_t dport = ntohs(addr.sin_port);
  const bool server_port = dport >= 17500 && dport < 18000;
  if ((dest == loopback || dest == Cfg().server) && dest != LocalAddr() && peer && !server_port) {
    const uint32_t client = t_tunnel_client ? PeerFor(t_tunnel_client) : 0;
    addr.sin_addr.s_addr = client ? client : peer;
    if (Cfg().trace) {
      static std::atomic<uint32_t> redirected{0};
      const uint32_t n = ++redirected;
      if (n <= 8 || (n & (n - 1)) == 0)
        REXLOG_INFO("[udp] redirect #{} {}:{} -> {} {}", n, IpStr(dest), dport, client ? "tunnel client" : "last peer",
                    IpStr(addr.sin_addr.s_addr));
    }
  }
  if (Tunneled() && IsTunnelAddress(addr.sin_addr.s_addr)) {
    std::vector<char> packet(16 + length);
    std::memcpy(packet.data(), "NHLT\x04\0\0\0", 8);
    std::memcpy(packet.data() + 8, &addr.sin_addr.s_addr, 4);
    uint16_t sport;
    {
      std::lock_guard lock(g_dgram_mutex);
      sport = PortOf(socket, native);
    }
    // Straight to the player when the direct path is up and faster (online/client/network/direct_path.h).
    if (nhl::online::direct::Send(addr.sin_addr.s_addr, dport, sport, data, length)) {
      CountDatagram("send", socket, addr.sin_addr.s_addr, dport, int(length));
      return int(length);
    }
    std::memcpy(packet.data() + 12, &dport, 2);
    std::memcpy(packet.data() + 14, &sport, 2);
    std::memcpy(packet.data() + 16, data, length);
    if (::send(Cfg().tunnel, packet.data(), int(packet.size()), 0) < 0) {
      const int error = WSAGetLastError();
      CountDatagram("send FAILED (tunnel)", socket, addr.sin_addr.s_addr, dport, error);
      WSASetLastError(error);
      return -1;
    }
    CountDatagram("send", socket, addr.sin_addr.s_addr, dport, int(length));
    return int(length);
  }
  const int n = ::sendto(native, reinterpret_cast<const char*>(data), int(length), 0,
                         reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
  if (n >= 0) {
    CountDatagram("send", socket, addr.sin_addr.s_addr, ntohs(addr.sin_port), n);
  } else {
    const int error = WSAGetLastError();
    CountDatagram("send FAILED", socket, addr.sin_addr.s_addr, ntohs(addr.sin_port), error);
    WSASetLastError(error);
  }
  return n;
}

void WatchPendingRecvs() {
  for (;;) {
    std::vector<std::pair<uint32_t, SOCKET>> armed;
    std::vector<rex::system::object_ref<rex::system::XEvent>> tunnel_events;
    {
      std::unique_lock lock(g_dgram_mutex);
      g_dgram_cv.wait(lock, [&] {
        armed.clear();
        for (const auto& [overlapped, op] : g_pending_recvs)
          if (!op.signaled) armed.emplace_back(overlapped, op.native);
        return !armed.empty();
      });
      for (auto& [overlapped, op] : g_pending_recvs) {
        if (!op.signaled && op.port && TunnelPending(op.port)) {
          op.signaled = true;
          if (op.event) tunnel_events.push_back(op.event);
        }
      }
    }
    for (const auto& event : tunnel_events) event->Set(0, false);
    fd_set set;
    FD_ZERO(&set);
    for (const auto& [overlapped, native] : armed) FD_SET(native, &set);
    timeval timeout{0, 5000};
    const int ready = ::select(0, &set, nullptr, nullptr, &timeout);
    if (ready < 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (ready <= 0) continue;
    std::vector<rex::system::object_ref<rex::system::XEvent>> events;
    {
      std::lock_guard lock(g_dgram_mutex);
      for (const auto& [overlapped, native] : armed) {
        auto it = g_pending_recvs.find(overlapped);
        if (FD_ISSET(native, &set) && it != g_pending_recvs.end() && !it->second.signaled &&
            it->second.native == native) {
          it->second.signaled = true;
          if (it->second.event) events.push_back(it->second.event);
        }
      }
    }
    for (const auto& event : events) event->Set(0, false);
  }
}

void StartRecvWatcher() {
  static std::once_flag once;
  std::call_once(once, [] { std::thread(WatchPendingRecvs).detach(); });
}

}  // namespace

// SOCKET socket(caller, af, type, protocol)
REX_HOOK_RAW(__imp__NetDll_socket) {
  NHL_SDK(NetDll_socket);
  const uint32_t a[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  const uint32_t type = ctx.r5.u32;
  CallSdk();
  if (Cfg().enabled && type == SOCK_DGRAM && ctx.r3.u32 != 0xFFFFFFFFu) {
    {
      std::lock_guard lock(g_dgram_mutex);
      g_dgram_sockets.insert(ctx.r3.u32);
    }
    StartTunnelReceiver();
  }
  if (Cfg().trace) {
    TraceCall("NetDll_socket", a, ctx.r3.u32);
    REXLOG_INFO("[online]   socket from {}", nhl::dev::GuestCallers(20));
  }
}

REX_HOOK_RAW(__imp__NetDll_closesocket) {
  NHL_SDK(NetDll_closesocket);
  const uint32_t socket = ctx.r4.u32;
  {
    std::lock_guard lock(g_dgram_mutex);
    uint16_t port = 0;
    if (auto it = g_dgram_port.find(socket); it != g_dgram_port.end()) {
      port = it->second;
      g_dgram_port.erase(it);
    }
    const bool datagram = g_dgram_sockets.erase(socket) != 0;
    std::erase_if(g_pending_recvs, [&](const auto& kv) { return kv.second.socket == socket; });
    // What is still queued for its port is nobody's now (TunnelReceive drops what comes next).
    if (datagram && !PortInUse(port)) g_tunnel_in.erase(port);
  }
  CallSdk();
  if (Cfg().trace) REXLOG_INFO("[online] closesocket({:08X})", socket);
}

// int getsockname(caller, socket, sockaddr* name, int* namelen): the SDK's is a
// stub. CommUDP reads the bound port to share one socket between peers.
REX_HOOK_RAW(__imp__NetDll_getsockname) {
  const uint32_t socket = ctx.r4.u32, name = ctx.r5.u32, namelen = ctx.r6.u32;
  SOCKET native;
  sockaddr_in local{};
  int len = sizeof(local);
  if (!name || !namelen || LoadBE32(base + namelen) < 16 || !NativeHandle(socket, native) ||
      ::getsockname(native, reinterpret_cast<sockaddr*>(&local), &len) != 0) {
    SetGuestError(ctx, base, 10022);  // WSAEINVAL
    ctx.r3.u64 = 0xFFFFFFFF;
    return;
  }
  // A socket that could not have the port it asked for (bind) reports that port: the game
  // sends to its peers on its own port number, as on the Xbox every copy has the same one.
  if (uint16_t port; TunnelPortOf(native, port)) local.sin_port = htons(port);
  StoreFrom(base, name, namelen, local);
  if (Cfg().trace)
    REXLOG_INFO("[online] getsockname({:08X}) -> {}:{}", socket, IpStr(local.sin_addr.s_addr),
                ntohs(local.sin_port));
  ctx.r3.u64 = 0;
}

// int sendto(caller, socket, buffer, length, flags, const sockaddr* to, tolen)
REX_HOOK_RAW(__imp__NetDll_sendto) {
  NHL_SDK(NetDll_sendto);
  const uint32_t socket = ctx.r4.u32, buffer = ctx.r5.u32, length = ctx.r6.u32, to = ctx.r8.u32;
  SOCKET native;
  if (!Cfg().enabled || !to || !IsDatagram(socket) || !NativeHandle(socket, native)) {
    if (Cfg().enabled && Cfg().trace && to)
      REXLOG_WARN("[udp] sendto on untracked socket {:08X} (SDK path)", socket);
    WSASetLastError(0);
    CallSdk();
    return ForwardWsaError(ctx, base, WSAGetLastError());
  }
  const int n = SendDatagram(base, socket, native, base + buffer, length, to);
  if (n < 0) SetGuestError(ctx, base, uint32_t(WSAGetLastError()));
  ctx.r3.u64 = uint32_t(n);
}

// int WSASendTo(caller, socket, WSABUF* buffers, count, DWORD* sent, flags,
//               const sockaddr* to, tolen, [stack] OVERLAPPED*, completion)
// VDP sockets pass the game-data length and the data as separate buffers;
// they go out concatenated, and the peer's VDP receive reads the same layout.
REX_HOOK_RAW(__imp__NetDll_WSASendTo) {
  NHL_SDK(NetDll_WSASendTo);
  const uint32_t socket = ctx.r4.u32, buffers = ctx.r5.u32, count = ctx.r6.u32,
                 sent = ctx.r7.u32, to = ctx.r9.u32;
  SOCKET native;
  if (!Cfg().enabled || !to || !IsDatagram(socket) || !NativeHandle(socket, native)) {
    if (Cfg().enabled && Cfg().trace && to)
      REXLOG_WARN("[udp] WSASendTo on untracked socket {:08X} (SDK path)", socket);
    return CallSdk();
  }
  std::vector<uint8_t> data;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t len = LoadBE32(base + buffers + i * 8), buf = LoadBE32(base + buffers + i * 8 + 4);
    data.insert(data.end(), base + buf, base + buf + len);
  }
  const int n = SendDatagram(base, socket, native, data.data(), uint32_t(data.size()), to);
  if (n < 0) {
    SetGuestError(ctx, base, uint32_t(WSAGetLastError()));
    ctx.r3.u64 = 0xFFFFFFFF;
    return;
  }
  if (sent) StoreBE32(base + sent, uint32_t(n));
  const uint32_t overlapped = StackArg(ctx, base, 8);
  if (overlapped) {
    StoreBE32(base + overlapped, 0);
    StoreBE32(base + overlapped + 4, uint32_t(n));
    SignalEvent(LoadBE32(base + overlapped + 16));
  }
  ctx.r3.u64 = 0;
}

// int recvfrom(caller, socket, buffer, length, flags, sockaddr* from, int* fromlen)
REX_HOOK_RAW(__imp__NetDll_recvfrom) {
  NHL_SDK(NetDll_recvfrom);
  const uint32_t socket = ctx.r4.u32;
  SOCKET native;
  if (!Cfg().enabled || !IsDatagram(socket) || !NativeHandle(socket, native)) {
    WSASetLastError(0);
    CallSdk();
    return ForwardWsaError(ctx, base, WSAGetLastError());
  }
  uint32_t error = 0;
  const int n = ReceiveDatagram(base, socket, native, ctx.r5.u32, ctx.r6.u32, ctx.r8.u32,
                                ctx.r9.u32, error);
  if (n < 0) SetGuestError(ctx, base, error);
  ctx.r3.u64 = uint32_t(n);
}

// int WSARecvFrom(caller, socket, WSABUF* buffers, count, DWORD* received,
//                 DWORD* flags, sockaddr* from, int* fromlen, [stack] OVERLAPPED*,
//                 completion). OVERLAPPED: +4 bytes transferred, +16 event.
REX_HOOK_RAW(__imp__NetDll_WSARecvFrom) {
  NHL_SDK(NetDll_WSARecvFrom);
  const uint32_t socket = ctx.r4.u32, buffers = ctx.r5.u32, count = ctx.r6.u32,
                 received = ctx.r7.u32, flags = ctx.r8.u32, from = ctx.r9.u32,
                 fromlen = ctx.r10.u32;
  const uint32_t overlapped = StackArg(ctx, base, 8);
  SOCKET native;
  if (!Cfg().enabled || !IsDatagram(socket) || !count || !NativeHandle(socket, native))
    return CallSdk();
  const uint32_t length = LoadBE32(base + buffers), buffer = LoadBE32(base + buffers + 4);
  const uint32_t event = overlapped ? LoadBE32(base + overlapped + 16) : 0;
  uint32_t error = 0;
  const int n = ReceiveDatagram(base, socket, native, buffer, length, from, fromlen, error);
  if (n >= 0) {
    if (received) StoreBE32(base + received, uint32_t(n));
    if (flags) StoreBE32(base + flags, 0);
    if (overlapped) StoreBE32(base + overlapped + 4, uint32_t(n));
    SignalEvent(event);
    ctx.r3.u64 = 0;
    return;
  }
  if (error != kWsaEWouldBlock || !overlapped) {
    SetGuestError(ctx, base, error);
    ctx.r3.u64 = 0xFFFFFFFF;
    return;
  }
  {
    std::lock_guard lock(g_dgram_mutex);
    g_pending_recvs[overlapped] = {socket, native, buffer, length, from, fromlen,
                                   REX_KERNEL_OBJECTS()->LookupObject<rex::system::XEvent>(event), false,
                                   Tunneled() ? PortOf(socket, native) : uint16_t(0)};
  }
  StartRecvWatcher();
  g_dgram_cv.notify_one();
  SetGuestError(ctx, base, kWsaIoPending);
  ctx.r3.u64 = 0xFFFFFFFF;
}

// BOOL WSAGetOverlappedResult(caller, socket, OVERLAPPED*, DWORD* transferred,
//                             wait, DWORD* flags)
REX_HOOK_RAW(__imp__NetDll_WSAGetOverlappedResult) {
  NHL_SDK(NetDll_WSAGetOverlappedResult);
  const uint32_t overlapped = ctx.r5.u32, transferred = ctx.r6.u32, flags = ctx.r8.u32;
  PendingRecv op;
  {
    std::lock_guard lock(g_dgram_mutex);
    auto it = g_pending_recvs.find(overlapped);
    if (it == g_pending_recvs.end()) return CallSdk();
    op = it->second;
  }
  uint32_t error = 0;
  const int n =
      ReceiveDatagram(base, op.socket, op.native, op.buffer, op.length, op.from, op.fromlen, error);
  {
    std::lock_guard lock(g_dgram_mutex);
    auto it = g_pending_recvs.find(overlapped);
    if (it != g_pending_recvs.end()) {
      if (n < 0 && error == kWsaEWouldBlock)
        it->second.signaled = false;
      else
        g_pending_recvs.erase(it);
    }
  }
  if (n >= 0) {
    if (transferred) StoreBE32(base + transferred, uint32_t(n));
    if (flags) StoreBE32(base + flags, 0);
    StoreBE32(base + overlapped + 4, uint32_t(n));
    ctx.r3.u64 = 1;
    return;
  }
  g_dgram_cv.notify_one();
  SetGuestError(ctx, base, error == kWsaEWouldBlock ? kWsaIoIncomplete : error);
  ctx.r3.u64 = 0;
}

// DWORD WSAWaitForMultipleEvents(count, WSAEVENT* events, wait_all, timeout_ms,
// alertable). The SDK passes wait_all straight through as the NT wait type
// (0 = WaitAll), so waiting for any one event sleeps until all fire, and it
// passes finite timeouts as absolute times.
REX_HOOK_RAW(__imp__NetDll_WSAWaitForMultipleEvents) {
  constexpr uint32_t kWaitAll = 0, kWaitAny = 1, kUserMode = 1, kStatusAlerted = 0x101;
  const uint32_t count = ctx.r3.u32, events = ctx.r4.u32, wait_all = ctx.r5.u32,
                 timeout_ms = ctx.r6.u32, alertable = ctx.r7.u32;
  if (count == 0 || count > 64 || !events) {
    SetGuestError(ctx, base, 87);
    ctx.r3.u64 = 0xFFFFFFFF;
    return;
  }
  uint64_t timeout = uint64_t(-int64_t(timeout_ms) * 10000);
  uint32_t status;
  do {
    status = rex::kernel::xboxkrnl::xeNtWaitForMultipleObjectsEx(
        count, reinterpret_cast<rex::be<uint32_t>*>(base + events), wait_all ? kWaitAll : kWaitAny,
        kUserMode, alertable, timeout_ms == 0xFFFFFFFF ? nullptr : &timeout);
  } while (status == kStatusAlerted);
  if (status >= 0x40000000 && status != 0x102) {  // not STATUS_TIMEOUT
    SetGuestError(ctx, base, 87);
    ctx.r3.u64 = 0xFFFFFFFF;
    return;
  }
  ctx.r3.u64 = status;
}

// --- OSDK roster check -------------------------------------------------------
// Online versus requires "the latest roster": the game fetches
// fetchClientConfig("OSDK_ROSTER") and sub_831E74F8(checker, url, ver, csum)
// returns 1 when the server's version equals the roster the game holds
// (otherwise it offers a roster download that we have no file for). The
// server publishes no roster, so that check is waved through; the same
// function also compares the local roster with a game's OSDK_rosterVersion
// when joining it, and that result stands, so players with different rosters
// (tools/content/roster_xbox.py) never share a match and desync. Searches carry the
// version too, and the Blaze server only pairs equal ones.
//
// The roster version (sub_82A08100) is a checksum of the roster tables in
// memory, so any roster change (edited lines, trades, created players, a
// loaded roster save; the profile can also load one by itself at sign-in)
// gives a version nobody else has. Custom rosters are therefore offline only:
// every online roster check first puts the online roster in memory, the
// built-in one (the Puck Peak roster the launcher installs,
// tools/content/roster_default.py) exported at boot once the game has set it up
// (sub_82A14F40), loaded back with the game's own roster load (sub_82A150B8,
// what Load Roster runs) and imported once more (sub_827AE8F8), since the
// load's own setup pass leaves some tables different on every run.
//
// That round trip does not give back the boot roster's version on every
// roster (on the Puck Peak pack the roster file's checksum and one table come
// out different), but it gives the same version from whatever roster was in
// memory, every time. So every player goes through it, custom roster or not,
// and they all search with that one version.
//
// The roster the player had goes back in on the game thread once the main
// menu shows again, so offline play keeps it, put back the way the game's own
// Load Roster does it (sub_82BB6F98: import, setup, sub_82A08410). When the
// roster is still the one a roster save last loaded (the profile loads one at
// sign-in), that save itself is loaded again, which gives back exactly the
// roster the player had. Otherwise the roster is exported as the game's own
// roster save writes it (the "rosters" file, sub_82BB7F58) and loaded from
// that, which matches saving it in the game and loading it in a new session:
// the four tables a roster save does not carry (0x14, 0x15, 0x17 and 0x18 of
// the version) come back as the built-in roster has them.
REX_EXTERN(sub_82A07D88);  // -> game database owner (+8 = database)
REX_EXTERN(sub_82A08100);  // (manager, out, size): roster version string
REX_EXTERN(sub_82A150B8);  // (manager, data): load a roster
REX_EXTERN(sub_827AE8F8);  // (owner, data, size): import roster tables
REX_EXTERN(sub_827B5D48);  // (database, id) -> roster file
REX_EXTERN(sub_827B5DB0);  // (database, id) -> roster file
REX_EXTERN(sub_827B8AA8);  // (roster file) -> exported size
REX_EXTERN(sub_827B8CA8);  // (roster file, out, size*): export
REX_EXTERN(sub_82A08410);  // (manager): after a roster load
namespace {
constexpr uint32_t kRosterManager = 0x83BD72A0;   // made by sub_82A171A8
constexpr uint32_t kRosterSetup = 0x83BD7188;     // what sub_82A14F40 sets up (sub_82BB6F98)
constexpr uint32_t kRostersFile = 0x82056EDC;     // "rosters": what a roster save holds
constexpr uint32_t kRosterTableIds = 0x82057188;  // +108 export, +112 size
constexpr uint32_t kGameDatabase = 0x82D93ADC;    // sub_8256F748's database owner
std::vector<uint8_t> g_builtin_roster;
std::string g_online_version;          // the roster version online play uses, once known
std::vector<uint8_t> g_player_roster;  // the player's own roster while the online one is in
std::atomic<bool> g_has_player_roster{false};
std::atomic<bool> g_main_menu{false};  // the main menu opened since the online roster went in
std::atomic<bool> g_gmc_opened{false};  // GM Connected opened: the online roster goes in
uint32_t g_roster_buffer = 0;          // guest copy handed to the export and the load
uint32_t g_roster_buffer_size = 0;
std::vector<uint8_t> g_save;           // the roster save the game last loaded
std::vector<uint8_t> g_save_loading;   // ... while that load runs
std::string g_save_version;            // the roster version that load left

// A frame for side calls below the hook's own stack.
void SideFrame(rex::CallFrame& call) { call.ctx.r1.u32 = (call.ctx.r1.u32 & ~15u) - 256; }

uint32_t RosterOwner(rex::CallFrame& call, uint8_t* base) {
  sub_82A07D88(call.ctx, base);
  return call.ctx.r3.u32;
}

std::string RosterVersion(PPCContext& ctx, uint8_t* base) {
  if (!LoadBE32(base + kGameDatabase)) return "";  // not made yet: asking would make it
  rex::CallFrame call(ctx);
  SideFrame(call);
  const uint32_t text = call.ctx.r1.u32 + 128;
  std::memset(base + text, 0, 64);
  call.ctx.r3.u32 = LoadBE32(base + kRosterManager);
  call.ctx.r4.u32 = text;
  call.ctx.r5.u32 = 64;
  sub_82A08100(call.ctx, base);
  const char* s = reinterpret_cast<const char*>(base + text);
  return std::string(s, strnlen(s, 63));
}

// A guest buffer of at least size bytes.
uint32_t RosterBuffer(uint32_t size) {
  if (size > g_roster_buffer_size) {
    if (g_roster_buffer) REX_KERNEL_MEMORY()->SystemHeapFree(g_roster_buffer);
    g_roster_buffer = GuestAlloc(size);
    g_roster_buffer_size = g_roster_buffer ? size : 0;
  }
  return g_roster_buffer;
}

// The roster in memory as the game's own export writes it (sub_831E7410's backup).
std::vector<uint8_t> ExportRoster(PPCContext& ctx, uint8_t* base) {
  rex::CallFrame call(ctx);
  SideFrame(call);
  const uint32_t owner = RosterOwner(call, base);
  const uint32_t db = owner ? LoadBE32(base + owner + 8) : 0;
  uint32_t size = 0;
  if (db) {
    call.ctx.r3.u32 = db;
    call.ctx.r4.u32 = LoadBE32(base + kRosterTableIds + 112);
    sub_827B5D48(call.ctx, base);
    if (call.ctx.r3.u32) {
      sub_827B8AA8(call.ctx, base);
      size = call.ctx.r3.u32;
    }
  }
  const uint32_t buffer = size && size <= 64u << 20 ? RosterBuffer(size) : 0;
  if (!buffer) return {};
  const uint32_t written = call.ctx.r1.u32 + 128;
  StoreBE32(base + written, size);
  call.ctx.r3.u32 = db;
  call.ctx.r4.u32 = LoadBE32(base + kRosterTableIds + 108);
  sub_827B5DB0(call.ctx, base);
  if (!call.ctx.r3.u32) return {};
  call.ctx.r4.u32 = buffer;
  call.ctx.r5.u32 = written;
  sub_827B8CA8(call.ctx, base);
  return std::vector<uint8_t>(base + buffer, base + buffer + size);
}

// The "rosters" file as the game's roster save writes it (sub_82BB7F58).
std::vector<uint8_t> ExportRosterSave(PPCContext& ctx, uint8_t* base) {
  rex::CallFrame call(ctx);
  SideFrame(call);
  const uint32_t owner = RosterOwner(call, base);
  const uint32_t db = owner ? LoadBE32(base + owner + 8) : 0;
  if (!db) return {};
  call.ctx.r3.u32 = db;
  call.ctx.r4.u32 = kRostersFile;
  sub_827B5D48(call.ctx, base);
  const uint32_t file = call.ctx.r3.u32;
  if (!file) return {};
  sub_827B8AA8(call.ctx, base);
  const uint32_t size = call.ctx.r3.u32;
  const uint32_t buffer = size && size <= 64u << 20 ? RosterBuffer(size) : 0;
  if (!buffer) return {};
  const uint32_t written = call.ctx.r1.u32 + 128;
  StoreBE32(base + written, size);
  call.ctx.r3.u32 = file;
  call.ctx.r4.u32 = buffer;
  call.ctx.r5.u32 = written;
  sub_827B8CA8(call.ctx, base);
  return std::vector<uint8_t>(base + buffer, base + buffer + size);
}

// A roster save loaded as the game's Load Roster does it (sub_82BB6F98).
void LoadRosterSave(PPCContext& ctx, uint8_t* base, const std::vector<uint8_t>& save) {
  const uint32_t size = uint32_t(save.size());
  const uint32_t buffer = RosterBuffer(size);
  if (!buffer) return;
  rex::CallFrame call(ctx);
  SideFrame(call);
  std::memcpy(base + buffer, save.data(), size);
  call.ctx.r3.u32 = RosterOwner(call, base);
  call.ctx.r4.u32 = buffer;
  call.ctx.r5.u32 = size;
  sub_827AE8F8(call.ctx, base);
  call.ctx.r3.u32 = LoadBE32(base + kRosterSetup);
  sub_82A14F40(call.ctx, base);
  call.ctx.r3.u32 = LoadBE32(base + kRosterManager);
  sub_82A08410(call.ctx, base);
}

// The game's roster load, then the same data imported once more.
void LoadRoster(PPCContext& ctx, uint8_t* base, const std::vector<uint8_t>& roster) {
  const uint32_t size = uint32_t(roster.size());
  const uint32_t buffer = RosterBuffer(size);
  if (!buffer) return;
  rex::CallFrame call(ctx);
  SideFrame(call);
  std::memcpy(base + buffer, roster.data(), size);
  call.ctx.r3.u32 = LoadBE32(base + kRosterManager);
  call.ctx.r4.u32 = buffer;
  sub_82A150B8(call.ctx, base);
  std::memcpy(base + buffer, roster.data(), size);
  call.ctx.r3.u32 = RosterOwner(call, base);
  call.ctx.r4.u32 = buffer;
  call.ctx.r5.u32 = size;
  sub_827AE8F8(call.ctx, base);
}

void SaveBuiltinRoster(PPCContext& ctx, uint8_t* base) {
  g_builtin_roster = ExportRoster(ctx, base);
  if (g_builtin_roster.empty()) {
    REXLOG_WARN("[online] roster: built-in roster not saved; a changed roster finds no matches");
    return;
  }
  REXLOG_INFO("[online] roster: built-in roster {} ({} bytes)", RosterVersion(ctx, base),
              g_builtin_roster.size());
}

// Before an online roster check: the online roster, keeping the player's own for offline.
void UseOnlineRoster(PPCContext& ctx, uint8_t* base) {
  if (g_builtin_roster.empty()) return;
  const std::string current = RosterVersion(ctx, base);
  if (current.empty() || current == g_online_version) return;
  if (!g_has_player_roster) {
    const bool as_loaded = !g_save.empty() && current == g_save_version;
    g_player_roster = as_loaded ? g_save : ExportRosterSave(ctx, base);
    g_has_player_roster = !g_player_roster.empty();
    REXLOG_INFO("[online] roster: the player's own kept for offline ({})",
                as_loaded ? "the roster save it was loaded from" : "exported");
  }
  LoadRoster(ctx, base, g_builtin_roster);
  const std::string online = RosterVersion(ctx, base);
  if (g_online_version.empty()) g_online_version = online;
  g_main_menu = false;
  if (online == g_online_version)
    REXLOG_INFO("[online] roster: {} -> online roster {}", current, online);
  else
    REXLOG_WARN("[online] roster: {} -> {}, not the online roster {}", current, online,
                g_online_version);
}

// Back at the main menu (on the game thread, between frames), out of every Blaze game:
// the player's own roster again.
void RestorePlayerRoster(PPCContext& ctx, uint8_t* base) {
  if (g_in_game.load()) return;  // still in an online game or lobby: wait
  if (!g_has_player_roster || !g_main_menu.exchange(false)) return;
  std::vector<uint8_t> roster = std::move(g_player_roster);
  g_player_roster.clear();
  g_has_player_roster = false;
  if (const std::string now = RosterVersion(ctx, base); now != g_online_version) {
    REXLOG_INFO("[online] roster: main menu, roster changed online ({}): keeping it", now);
    return;
  }
  LoadRosterSave(ctx, base, roster);
  REXLOG_INFO("[online] roster: main menu -> the player's own roster again ({})",
              RosterVersion(ctx, base));
}
}  // namespace

namespace nhl::online {
// From the asset loader's thread, for every loose asset opened. Each screen and
// background opens as it shows (loading too); a popup shows over the screen.
void OnAssetOpen(std::string_view path) {
  if (PathContains(path, "\\screens\\online\\gamesetup\\") && g_in_game.load() &&
      g_flash_on_setup.exchange(false))
    nhl::attention::Request("online match found");
  if (PathContains(path, "loadingscreenhub.big") && g_in_game.load())
    nhl::attention::Request("online game loading");
  if (PathContains(path, "\\screens\\online\\gamesetup\\")) {
    g_in_inviteable_game_setup.store(true, std::memory_order_relaxed);
  } else if ((PathContains(path, "\\screens\\") && !PathContains(path, "popup")) ||
             (PathContains(path, "\\background\\") && PathContains(path, ".big"))) {
    g_in_inviteable_game_setup.store(false, std::memory_order_relaxed);
  }
  // The main menu is showing.
  if (PathContains(path, "nhlmainmenubackground.big")) {
    if (g_has_player_roster.load(std::memory_order_relaxed)) g_main_menu = true;
    GmcIceOpen(false);
  }
}

// A GM Connected league names its players by the roster's player ids (the league template is
// made from the online roster). On another roster (a roster save loaded in the game, or by the
// profile at sign-in) its lines showed other men, the team failed the roster check, and a game
// against a friend split at the first faceoff: the copies' players differed. So GM Connected
// runs on the online roster, as online games do, and the main menu puts the player's back.
void GmcOpened() { g_gmc_opened = true; }
}  // namespace nhl::online

// Roster saves made before the 32-team roster (offline/rosters/roster_upgrade.h): the game reads a roster
// save only when it is exactly as big as its own (the roster in memory + 4, after the 0x2C
// header), so each one on an older layout is rebuilt on the game's roster and written back,
// before a profile signs in and loads one. The original goes to <user data>/roster-backups.
// NHL_ROSTER_UPGRADE_DUMP=<folder>: <save>.old.db, current.db and <save>.upgraded.db there.
REX_EXTERN(sub_82BB6EE0);  // (source, size, out, out size) -> bytes inflated (Load Roster's)
REX_EXTERN(sub_82BB6E18);  // (source, size, out, out size) -> bytes deflated (the roster save's)
namespace {
void UpgradeOldRosterSaves(PPCContext& ctx, uint8_t* base) {
  namespace ru = nhl::roster_upgrade;
  const auto saves = ru::RosterSaves();
  if (saves.empty()) return;
  constexpr uint32_t kBuffer = 16u << 20;
  const uint32_t in = GuestAlloc(kBuffer), out = GuestAlloc(kBuffer);
  struct Free {  // both go back to the guest heap however this returns: it runs once, at boot
    uint32_t block;
    ~Free() {
      if (block) REX_KERNEL_MEMORY()->SystemHeapFree(block);
    }
  } free_in{in}, free_out{out};
  if (!in || !out) return;
  const char* dump_dir = std::getenv("NHL_ROSTER_UPGRADE_DUMP");
  auto dump = [&](const std::filesystem::path& name, const std::vector<uint8_t>& data) {
    if (!dump_dir || !*dump_dir) return;
    std::ofstream(std::filesystem::path(dump_dir) / name, std::ios::binary)
        .write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  };
  auto guest = [&](auto fn, uint32_t src, uint32_t size, uint32_t dst, uint32_t cap) {
    rex::CallFrame call(ctx);
    SideFrame(call);
    call.ctx.r3.u64 = src;
    call.ctx.r4.u64 = size;
    call.ctx.r5.u64 = dst;
    call.ctx.r6.u64 = cap;
    fn(call.ctx, base);
    return call.ctx.r3.u32;
  };
  std::vector<uint8_t> current;
  uint32_t section = 0;
  // UTF-8 for the log: path::string() converts to the ANSI code page and throws on a name it
  // can't hold, which would end the game at boot. File names stay paths.
  auto utf8 = [](const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
  };
  for (const auto& path : saves) {
    const std::filesystem::path leaf = path.filename();
    const std::string name = utf8(leaf);
    std::vector<uint8_t> file;
    {
      std::ifstream f(path, std::ios::binary);
      file.assign(std::istreambuf_iterator<char>(f), {});
    }
    const auto parts = ru::ReadSave(file);
    if (!parts || parts->zlib.size() > kBuffer) continue;
    if (current.empty()) {
      current = ExportRosterSave(ctx, base);
      if (current.empty() || current.size() + 4 > kBuffer) {
        REXLOG_WARN("[roster] the game's roster could not be exported: old roster saves are not upgraded");
        return;
      }
      section = uint32_t(current.size()) + 4;
      dump("current.db", current);
    }
    if (parts->section_size == section) continue;  // saved by this game
    std::memcpy(base + in, parts->zlib.data(), parts->zlib.size());
    const uint32_t inflated = guest(sub_82BB6EE0, in, uint32_t(parts->zlib.size()), out, kBuffer);
    if (!inflated || inflated >= kBuffer) continue;
    const std::vector<uint8_t> old(base + out, base + out + inflated);
    if (!ru::IsOlderLayout(old, current)) {
      REXLOG_INFO("[roster] {}: a roster save of another size ({} bytes), left as it is", name, file.size());
      continue;
    }
    dump(std::filesystem::path(leaf).concat(".old.db"), old);
    std::string why;
    auto upgraded = ru::UpgradeRoster(old, current, &why);
    if (!upgraded) {
      REXLOG_WARN("[roster] {}: saved before the 32-team roster, could not be upgraded: {}", name, why);
      continue;
    }
    dump(std::filesystem::path(leaf).concat(".upgraded.db"), *upgraded);
    upgraded->resize(section, 0xDB);  // the 4 bytes after the roster: DB DB DB DB, as the game writes them
    std::memcpy(base + in, upgraded->data(), section);
    const uint32_t deflated = guest(sub_82BB6E18, in, section, out, section - 4);
    const auto rewrapped = deflated && deflated <= section - 4
                               ? ru::Rewrap(file, std::vector<uint8_t>(base + out, base + out + deflated), section)
                               : std::nullopt;
    if (!rewrapped) {
      REXLOG_WARN("[roster] {}: saved before the 32-team roster, could not be compressed", name);
      continue;
    }
    std::error_code ec;
    const auto backups = ru::UserRoot() / "roster-backups" / path.parent_path().parent_path().parent_path()
                                                                 .parent_path().filename();
    std::filesystem::create_directories(backups, ec);
    auto backup = backups / leaf;  // a different file of that name kept already: name.2, .3, ...
    for (int n = 2; std::filesystem::exists(backup, ec) && std::filesystem::file_size(backup, ec) != file.size(); ++n)
      backup = backups / std::filesystem::path(leaf).concat("." + std::to_string(n));
    if (!std::filesystem::exists(backup, ec)) std::filesystem::copy_file(path, backup, ec);
    if (ec) {
      REXLOG_WARN("[roster] {}: no backup could be made ({}), left as it is", name, ec.message());
      continue;
    }
    const auto temp = std::filesystem::path(path).concat(".new");
    std::ofstream(temp, std::ios::binary)
        .write(reinterpret_cast<const char*>(rewrapped->data()), std::streamsize(rewrapped->size()));
    std::filesystem::rename(temp, path, ec);
    if (ec) {
      REXLOG_WARN("[roster] {}: the upgraded save could not be written ({})", name, ec.message());
      std::filesystem::remove(temp, ec);
      continue;
    }
    REXLOG_INFO("[roster] {}: saved before the 32-team roster, upgraded ({} -> {} bytes; {}; the original is in {})",
                name, file.size(), rewrapped->size(), why, utf8(backup));
  }
}
}  // namespace

// Saves made before the PWHL expansion (offline/pwhl/save_convert.h): roster, Season, Be a GM and Be a Pro saves on an
// older database layout, rebuilt on the new one with the game's inflate and deflate. After UpgradeOldRosterSaves, so a
// roster from before the 32-team roster gets that upgrade (and its 32-team content) first.
namespace {
void ConvertSavesForPwhl(PPCContext& ctx, uint8_t* base) {
  constexpr uint32_t kBuffer = 24u << 20;  // the converter's limit is 20 MB
  const uint32_t in = GuestAlloc(kBuffer), out = GuestAlloc(kBuffer);
  struct Free {
    uint32_t block;
    ~Free() {
      if (block) REX_KERNEL_MEMORY()->SystemHeapFree(block);
    }
  } free_in{in}, free_out{out};
  if (!in || !out) return;
  auto guest = [&](auto fn, uint32_t size, uint32_t cap) {
    rex::CallFrame call(ctx);
    SideFrame(call);
    call.ctx.r3.u64 = in;
    call.ctx.r4.u64 = size;
    call.ctx.r5.u64 = out;
    call.ctx.r6.u64 = cap;
    fn(call.ctx, base);
    return call.ctx.r3.u32;
  };
  const nhl::pwhl::Inflate inflate = [&](const std::vector<uint8_t>& stream, uint32_t capacity) {
    if (stream.size() > kBuffer || capacity > kBuffer) return std::vector<uint8_t>();
    std::memcpy(base + in, stream.data(), stream.size());
    const uint32_t n = guest(sub_82BB6EE0, uint32_t(stream.size()), capacity);
    return n && n <= capacity ? std::vector<uint8_t>(base + out, base + out + n) : std::vector<uint8_t>();
  };
  const nhl::pwhl::Deflate deflate = [&](const uint8_t* data, uint32_t size, uint32_t capacity) {
    if (size > kBuffer || capacity > kBuffer) return std::vector<uint8_t>();
    std::memcpy(base + in, data, size);
    const uint32_t n = guest(sub_82BB6E18, size, capacity);
    return n && n <= capacity ? std::vector<uint8_t>(base + out, base + out + n) : std::vector<uint8_t>();
  };
  if (const int n = nhl::pwhl::ConvertSaves(inflate, deflate))
    REXLOG_INFO("[pwhl] {} save(s) converted to the PWHL layout", n);
}
}  // namespace

// The game sets the roster up once at boot (the call returning to 0x829CD73C)
// and after every roster load (sub_82A150B8, sub_82A15228, ...); the boot one
// leaves the built-in roster before the player can change it.
REX_EXTERN(__imp__sub_82A14F40);
extern "C" REX_FUNC(sub_82A14F40) {
  const uint32_t from = uint32_t(ctx.lr);
  __imp__sub_82A14F40(ctx, base);
  static bool upgraded = false;
  if (!upgraded && from == 0x829CD73C) {
    upgraded = true;
    UpgradeOldRosterSaves(ctx, base);
    ConvertSavesForPwhl(ctx, base);
  }
  static bool saved = false;
  if (saved || from != 0x829CD73C || !Cfg().enabled) return;
  saved = true;
  SaveBuiltinRoster(ctx, base);
}

// A front-end task's update on the game thread (several a frame, from the task tree
// sub_828ADFD8); the online roster check runs below it too, and between two of them
// nothing is in the middle of reading the roster.
REX_EXTERN(__imp__sub_8314E1A0);
extern "C" REX_FUNC(sub_8314E1A0) {
  if (g_gmc_opened.exchange(false, std::memory_order_relaxed) && Cfg().enabled) {
    UseOnlineRoster(ctx, base);
  } else if (g_main_menu.load(std::memory_order_relaxed)) {
    RestorePlayerRoster(ctx, base);
  }
  __imp__sub_8314E1A0(ctx, base);
}

// The game's Load Roster (also the profile's at sign-in) and its import: keep the roster
// save it loads and the version it leaves, to load that same save again after online play.
REX_EXTERN(__imp__sub_82BB6F98);
extern "C" REX_FUNC(sub_82BB6F98) {
  g_save_loading.clear();
  __imp__sub_82BB6F98(ctx, base);
  if (!g_save_loading.empty()) {
    REXLOG_INFO("[roster] a roster save loaded ({} bytes, version {})", g_save_loading.size(), RosterVersion(ctx, base));
    if (const char* dir = std::getenv("NHL_ROSTER_UPGRADE_DUMP"); dir && *dir) {
      const auto loaded = ExportRosterSave(ctx, base);
      std::ofstream(std::filesystem::path(dir) / "loaded.db", std::ios::binary)
          .write(reinterpret_cast<const char*>(loaded.data()), std::streamsize(loaded.size()));
    }
  }
  if (g_save_loading.empty() || !Cfg().enabled) return;
  g_save = std::move(g_save_loading);
  g_save_loading.clear();
  g_save_version = RosterVersion(ctx, base);
}
REX_EXTERN(__imp__sub_827AE8F8);
extern "C" REX_FUNC(sub_827AE8F8) {
  // sub_82BB6F98's import of the roster save (it also loads small saves of other kinds).
  if (uint32_t(ctx.lr) == 0x82BB702C && ctx.r5.u32 > (1u << 20))
    g_save_loading.assign(base + ctx.r4.u32, base + ctx.r4.u32 + ctx.r5.u32);
  __imp__sub_827AE8F8(ctx, base);
}

REX_EXTERN(__imp__sub_831E74F8);
extern "C" REX_FUNC(sub_831E74F8) {
  const uint32_t sp = ctx.r1.u32 - 176, ver = ctx.r5.u32;
  if (Cfg().enabled) UseOnlineRoster(ctx, base);
  __imp__sub_831E74F8(ctx, base);
  if (!Cfg().enabled) return;
  const char* server = ver ? reinterpret_cast<const char*>(base + ver) : "";
  if (Cfg().trace)
    REXLOG_INFO("[online] roster check: server '{}' local '{}' -> {}", server,
                reinterpret_cast<const char*>(base + sp + 80), ctx.r3.u32);
  if (!*server) ctx.r3.u64 = 1;
}

// --- Online period lengths ----------------------------------------------------------
// The online game settings (sub_831ED210) register setting 1, the period
// length, through sub_831ECC80(settings, id, count, minutes[], label keys[], ...)
// with 5/10/15/20 minutes. 3 minutes is added in front, labelled by the text
// key "3MIN" that tools/content/roster_default.py adds to the text databases.
REX_EXTERN(__imp__sub_831ECC80);
// (Also: setting 21 becomes Create Game Session's Ejections, online/client/lobby/session_settings.cpp.)
extern "C" REX_FUNC(sub_831ECC80) {
  constexpr uint32_t kPeriodLength = 1, kShort = 3;
  nhl::online::BeforeSettingRegistered(ctx, base);
  const uint32_t id = ctx.r4.u32, count = ctx.r5.u32, minutes = ctx.r6.u32, labels = ctx.r7.u32;
  if (id == kPeriodLength && count == 4 && minutes && labels && LoadBE32(base + minutes) == 5) {
    // The list outlives the call: one copy, made once.
    static const uint32_t list = [&] {
      const uint32_t p = GuestAlloc(5 * 4 + 5 * 4 + 8);
      if (!p) return 0u;
      StoreBE32(base + p, kShort);
      std::memcpy(base + p + 4, base + minutes, 4 * 4);
      StoreBE32(base + p + 20, p + 40);
      std::memcpy(base + p + 24, base + labels, 4 * 4);
      std::memcpy(base + p + 40, "3MIN", 5);
      return p;
    }();
    if (list) {
      ctx.r5.u64 = 5;
      ctx.r6.u64 = list;
      ctx.r7.u64 = list + 20;
    }
  }
  __imp__sub_831ECC80(ctx, base);
}

// --- Test rigs: short periods ---------------------------------------------------------
// sub_83475D50(period) is the length of a period on the game clock in seconds: 20 minutes,
// 5 for some overtimes. The period length setting (and Blaze's PeriodLength attribute) never
// reaches it, so an online match is three real-time 20-minute periods whatever was asked.
// NHL_TEST_PERIOD_SECONDS=<s> (test rigs only, every copy of the match alike: it is sim state)
// caps it, so a whole match fits a short run (otp_match.ps1 -PeriodMinutes).
REX_EXTERN(__imp__sub_83475D50);
extern "C" REX_FUNC(sub_83475D50) {
  __imp__sub_83475D50(ctx, base);
  static const int cap = [] {
    const char* v = std::getenv("NHL_TEST_PERIOD_SECONDS");
    const int s = v ? std::atoi(v) : 0;
    if (s > 0) REXLOG_INFO("[online] test periods: {} s on the game clock", s);
    return s > 0 && s < 1200 ? s : 0;
  }();
  if (cap > 0 && ctx.r3.s16 > cap) ctx.r3.s64 = cap;
  // NHL_TEST_EVENTS "end" (shared/diagnostics/test_events.h): from that tick on, every period is 1 s.
  if (const int end = nhl::test_events::PeriodCap(); end > 0 && ctx.r3.s16 > end) ctx.r3.s64 = end;
}

// --- Tuner set check -----------------------------------------------------------
// Before a match the game checks its gameplay tuner set against the server's
// (OSDK custom data) and, when it is not current, demands a download. The
// listener's "not current" (sub_82BCB3C0) and "success" (sub_82BCB360) events
// take the same arguments; every recomp player runs the shipped tuner set, so
// online the check always succeeds.
REX_EXTERN(__imp__sub_82BCB360);
REX_EXTERN(__imp__sub_82BCB3C0);
extern "C" REX_FUNC(sub_82BCB3C0) {
  if (!Cfg().enabled) return __imp__sub_82BCB3C0(ctx, base);
  if (Cfg().trace) REXLOG_INFO("[online] tuner set check: not current -> treated as current");
  __imp__sub_82BCB360(ctx, base);
}
// The same for a failed download (sub_82BCB480, r5 != 1; 1 is a cancel): a spectator's check
// ends there (EVENT_TUNER_DOWNLOAD_FAILURE_UNDEFINED), and its loading screen then stopped on
// "Dynamic Ratings could not be downloaded".
REX_EXTERN(__imp__sub_82BCB480);
extern "C" REX_FUNC(sub_82BCB480) {
  if (!Cfg().enabled || ctx.r5.u32 == 1) return __imp__sub_82BCB480(ctx, base);
  if (Cfg().trace) REXLOG_INFO("[online] tuner set download failed -> treated as current");
  __imp__sub_82BCB360(ctx, base);
}

// --- EASHL and HUT Seasons with fewer items --------------------------------------------
// The Online Seasons hubs add their items through sub_82C43360(menu, label, id, enabled):
// EASHL's (sub_831855A8) Play Game, Playoffs, Leaderboards (id 2) and Trophies; Hockey
// Ultimate Team's (sub_83185758) Play Game (0), Playoffs (1), My Team (2), Leaderboards (3)
// and Trophies (4). RinkSide keeps club standings on its website, so EASHL leaves out
// Leaderboards; HUT keeps Play Game, My Team and Leaderboards (its divisions count, the
// server ranks clubs by them: StatsComponent's HUT board) and leaves out Playoffs and
// Trophies, which the server has none of. The others keep their ids, which the menus'
// selection handlers go by.
namespace {
enum class SeasonsMenu { None, Eashl, Hut };
thread_local SeasonsMenu g_seasons_menu = SeasonsMenu::None;
}
REX_EXTERN(__imp__sub_831855A8);
REX_EXTERN(__imp__sub_83185758);
REX_EXTERN(__imp__sub_82C43360);
extern "C" REX_FUNC(sub_831855A8) {
  g_seasons_menu = SeasonsMenu::Eashl;
  __imp__sub_831855A8(ctx, base);
  g_seasons_menu = SeasonsMenu::None;
}
extern "C" REX_FUNC(sub_83185758) {
  g_seasons_menu = SeasonsMenu::Hut;
  __imp__sub_83185758(ctx, base);
  g_seasons_menu = SeasonsMenu::None;
}
extern "C" REX_FUNC(sub_82C43360) {
  const uint32_t id = ctx.r5.u32;
  if (g_seasons_menu == SeasonsMenu::Eashl && id == 2) return;
  if (g_seasons_menu == SeasonsMenu::Hut && id != 0 && id != 2 && id != 3) return;
  __imp__sub_82C43360(ctx, base);
}

// --- HUT jerseys and logos ----------------------------------------------------------------
// A custom card's kind (its custom subtype: 1 logo, 2 home jersey, 3 away jersey, 4 arena)
// is a byte of the game's card record (+672, read by sub_82F999C8) that the server's card
// data does not carry. Every jersey and logo card had none, so My Collection hid them (none
// could be made active) and the club wore Anaheim's home jersey and logo whatever the squad
// named. The kind follows from the card's DBID (+616) as the game numbers them
// (CARDHOUSE_DBID_BADGE 6000000, CARDHOUSE_DBID_KIT 6300000) and as online/zamboni's kit
// cards do: logos 6000000-6099999, home jerseys 6300000-6399999, away jerseys
// 6400000-6499999. The card's team (+676) comes from the server already.
REX_EXTERN(__imp__sub_82F999C8);
extern "C" REX_FUNC(sub_82F999C8) {
  const uint32_t card = ctx.r3.u32;
  __imp__sub_82F999C8(ctx, base);
  if (ctx.r3.u32 != 0) return;
  const uint32_t dbid = REX_LOAD_U32(card + 616);
  if (dbid >= 6000000 && dbid < 6100000) ctx.r3.u64 = 1;
  else if (dbid >= 6300000 && dbid < 6400000) ctx.r3.u64 = 2;
  else if (dbid >= 6400000 && dbid < 6500000) ctx.r3.u64 = 3;
}

// A logo or jersey card's asset (+680, read by sub_82F999D0); the server's card data has
// none, so every logo was asset 0, Anaheim's, and every jersey its team's first. A logo's is
// its team's logo, the card's team (+676). A jersey's is its team's jersey it stands for, as
// the club's jersey's uniform id is DBID * 100 + asset (online/client HUT: a club's jerseys): the
// server sends its number (its team's current home or away jersey) as the card's jersey
// number (JERS, the card record's +80 at +88).
REX_EXTERN(__imp__sub_82F999D0);
extern "C" REX_FUNC(sub_82F999D0) {
  const uint32_t card = ctx.r3.u32;
  __imp__sub_82F999D0(ctx, base);
  if (ctx.r3.u32 != 0) return;
  const uint32_t dbid = REX_LOAD_U32(card + 616);
  if (dbid >= 6000000 && dbid < 6100000) ctx.r3.u64 = REX_LOAD_U32(card + 676);
  else if (dbid >= 6300000 && dbid < 6500000) ctx.r3.u64 = REX_LOAD_U8(card + 88);
}

// sub_82FE5670(club, card id, DBID, kind, &info) describes a card for My Collection; its
// picture is info's ASSET_ID (+80, a string), which the game leaves "0" for a custom card,
// so every logo card showed the Ducks' logo (asset 0) and every jersey card a blank jersey.
// A logo card's (6000000 + its team's art id: the server numbers them so, tools/content/hut_cards.py)
// is that logo; a jersey card's (6300000 + team home,
// 6400000 + team away) is its jersey's picture (fe/ion/artassets/jerseys/jersey_*), named by
// the game from its team and asset (info +140: the jersey's number, see sub_82F999D0) as its
// kit details do (sub_82F720E0(team, asset, &name, size)).
REX_EXTERN(__imp__sub_82FE5670);
extern "C" REX_FUNC(sub_82FE5670) {
  const uint32_t info = ctx.r7.u32, dbid = ctx.r5.u32 & 0xFFFFFF;
  __imp__sub_82FE5670(ctx, base);
  PPCContext c = ctx;
  c.r1.u64 = ctx.r1.u32 - 0x100;  // the name goes below the caller's stack, the calls below it
  const uint32_t name = ctx.r1.u32 - 0x40;
  if (dbid >= 6000000 && dbid < 6100000) {
    c.r3.u64 = info + 80;
    c.r4.u64 = 0x8232DE14;  // "%d"
    c.r5.u64 = dbid - 6000000;
    sub_826EF3E0(c, base);
  } else if (dbid >= 6300000 && dbid < 6500000) {
    REX_STORE_U32(name, 0);
    c.r3.u64 = dbid % 100000;  // its team
    c.r4.u64 = REX_LOAD_U32(info + 140);
    c.r5.u64 = name;
    c.r6.u64 = 32;
    sub_82F720E0(c, base);
    if (REX_LOAD_U8(name) == 0) return;
    c = ctx;
    c.r1.u64 = ctx.r1.u32 - 0x100;
    c.r3.u64 = info + 80;
    c.r4.u64 = 0x8232E12C;  // "%s"
    c.r5.u64 = name;
    sub_826EF3E0(c, base);
  }
}

// --- HUT: a club's jerseys --------------------------------------------------------------
// A HUT club (a custom team: 130000 is the local user's club in every HUT game, 140000 single
// player's opponent, 130001 the online one) wears its active home and away jersey cards,
// applied in My Collection and kept on the server. The game names them kit card DBID * 100 +
// asset (Boston's home kit card 6300002 -> 630000217), which it can only draw as a blank
// "custom" jersey. A kit card is numbered by its team (6300000 + team home, 6400000 + team
// away), so the club's jerseys are those teams' NHL jerseys instead: its Select Jerseys lists
// the home card's team's home jersey and the away card's team's away jersey, and the game is
// played in them. Both consoles of an online game read the clubs' kits from the server, so
// they agree on them.
namespace {

constexpr uint32_t kAptTop = 0x83D953D8;          // the Apt natives' argument stack: top index
constexpr uint32_t kAptArgs = 0x83D953E0;         // ... and its values
constexpr uint32_t kGameSetup = 0x83D94190;       // ION_GameSetup's service
constexpr uint32_t kUniformService = 0x83D942E8;  // ION_Uniform's
constexpr uint32_t kUniformList = 0x83B5CFD8;     // ION_Uniform.GetIDs's list
constexpr uint32_t kCustomTeams = 100000;         // custom (HUT) team ids are above, NHL teams below

// The native's argument k (-1 is the first) as an int.
uint32_t AptArg(PPCContext &ctx, uint8_t *base, int k) {
  PPCContext c = ctx;
  c.r3.u64 = REX_LOAD_U32(REX_LOAD_U32(kAptArgs) + (REX_LOAD_U32(kAptTop) + k) * 4);
  sub_8247AE78(c, base);
  return c.r3.u32;
}

// r3 = vcall(object, offset, r4..r8).
uint32_t VCall(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t offset, uint64_t r4 = 0,
               uint64_t r5 = 0, uint64_t r6 = 0, uint64_t r7 = 0, uint64_t r8 = 0) {
  const uint32_t fn = REX_LOAD_U32(REX_LOAD_U32(object) + offset);
  PPCContext c = ctx;
  c.r3.u64 = object;
  c.r4.u64 = r4;
  c.r5.u64 = r5;
  c.r6.u64 = r6;
  c.r7.u64 = r7;
  c.r8.u64 = r8;
  {
    PPCContext &ctx = c;  // REX_CALL_INDIRECT_FUNC calls with `ctx`
    REX_CALL_INDIRECT_FUNC(fn);
  }
  return c.r3.u32;
}

// A team's jerseys as ION_Uniform.GetIDs lists them (an NHL team's are team * 100 + n), left
// in its list.
std::vector<uint32_t> TeamUniforms(PPCContext &ctx, uint8_t *base, uint32_t team, uint32_t filter = 0,
                                   uint32_t column = 0, uint32_t order = 1) {
  PPCContext c = ctx;
  c.r3.u64 = kUniformList;
  sub_826EB708(c, base);
  VCall(ctx, base, REX_LOAD_U32(kUniformService), 4, team, filter, column, order, kUniformList);
  std::vector<uint32_t> ids;
  const uint32_t list = REX_LOAD_U32(kUniformList + 4);  // its items at +32, how many at +40
  const uint32_t items = list ? REX_LOAD_U32(list + 32) : 0, count = list ? REX_LOAD_U32(list + 40) : 0;
  for (uint32_t i = 0; i < count; ++i) {
    c.r3.u64 = REX_LOAD_U32(items + 4 * i);
    sub_8247AE78(c, base);
    ids.push_back(c.r3.u32);
  }
  return ids;
}

// The NHL jersey a club's kit stands for: its card's team's jersey that the asset names (the
// server sends the team's current home or away jersey's number, fcc_kituniforms), or the
// team's first jersey if it has no such one; 0 for a jersey that isn't a home or away kit
// card's.
uint32_t KitJersey(PPCContext &ctx, uint8_t *base, uint32_t uniform) {
  const uint32_t dbid = uniform / 100;
  if (dbid < 6300000 || dbid >= 6500000) return 0;
  const uint32_t team = dbid % kCustomTeams, jersey = team * 100 + uniform % 100;
  const std::vector<uint32_t> jerseys = TeamUniforms(ctx, base, team);
  if (jerseys.empty()) return 0;
  return std::find(jerseys.begin(), jerseys.end(), jersey) != jerseys.end() ? jersey : jerseys[0];
}

// A HUT club's jerseys: its kits' NHL jerseys (empty for a team that isn't a club, or a club
// with no kit the game can't draw).
std::vector<uint32_t> ClubJerseys(PPCContext &ctx, uint8_t *base, uint32_t team, uint32_t filter = 0,
                                  uint32_t column = 0, uint32_t order = 1) {
  std::vector<uint32_t> jerseys;
  if (team < kCustomTeams) return jerseys;
  for (const uint32_t kit : TeamUniforms(ctx, base, team, filter, column, order)) {
    const uint32_t jersey = KitJersey(ctx, base, kit);
    if (jersey == 0) return {};
    if (std::find(jerseys.begin(), jerseys.end(), jersey) == jerseys.end()) jerseys.push_back(jersey);
  }
  return jerseys;
}

}  // namespace

// ION_Uniform.GetIDs(team, filter, column, order) (sub_826F2770): a HUT club's jerseys are its
// kits' NHL jerseys.
REX_EXTERN(__imp__sub_826F2770);
extern "C" REX_FUNC(sub_826F2770) {
  const std::vector<uint32_t> jerseys = ClubJerseys(ctx, base, AptArg(ctx, base, -1), AptArg(ctx, base, -2),
                                                    AptArg(ctx, base, -3), AptArg(ctx, base, -4));
  if (jerseys.empty()) {
    __imp__sub_826F2770(ctx, base);
    return;
  }
  PPCContext c = ctx;
  c.r3.u64 = kUniformList;
  sub_826EB708(c, base);  // a new list
  for (uint32_t i = 0; i < jerseys.size(); ++i) {
    c = ctx;
    c.r3.u64 = kUniformList;
    c.r4.u64 = i;
    c.r5.u64 = jerseys[i];
    sub_826EBA18(c, base);  // list[i] = jersey
  }
  ctx.r3.u64 = REX_LOAD_U32(kUniformList + 4);
}

// --- Sign-in: the country step ------------------------------------------------------------
// At "Connecting to the RinkSide servers" an OSDK task (sub_82E6DF78) reads the player's Live
// locale (NetConnStatus('locu') through the user object). While it is unknown ("ZZ") and the
// Live user-info request is in flight (NetConnStatus('xnfo') = '~inp'), the task waits for it,
// up to 20 s (state 1, deadline at +20), checking only the locale. That request is XLIVEBASE
// 0x5000F, which the SDK fails at once, so every sign-in sat out the full 20 s and then went on
// with the country unknown. The wait now ends once the request is no longer in flight; the
// country stays unknown, as it did after the 20 s.
static std::atomic<bool> g_sign_in_started{false};
bool nhl::online::SignInStarted() { return g_sign_in_started.load(std::memory_order_relaxed); }

REX_EXTERN(__imp__sub_82E6DF78);
extern "C" REX_FUNC(sub_82E6DF78) {
  g_sign_in_started.store(true, std::memory_order_relaxed);
  const uint32_t task = ctx.r3.u32, now = ctx.r4.u32;
  if (Cfg().enabled && task && REX_LOAD_U32(task + 16) == 1) {
    PPCContext c = ctx;
    sub_82E6D870(c, base);  // the user object, as the task gets it
    const uint32_t user = c.r3.u32 ? VCall(ctx, base, c.r3.u32, 20) : 0;
    c = ctx;
    c.r3.u64 = 0x786E666F;  // 'xnfo'
    c.r4.u64 = user;
    c.r5.u64 = 0;
    c.r6.u64 = 0;
    sub_82579728(c, base);  // NetConnStatus
    if (c.r3.u32 != 0x7E696E70) StoreBE32(base + task + 20, now - 1);  // not '~inp': deadline passed
  }
  __imp__sub_82E6DF78(ctx, base);
}

// ION_GameSetup.GetUniform(side) (sub_826F0128), the jersey Select Jerseys starts on: a HUT
// club's is still one of its kits; it is that kit's NHL jersey.
REX_EXTERN(__imp__sub_826F0128);
extern "C" REX_FUNC(sub_826F0128) {
  const uint32_t side = AptArg(ctx, base, -1);
  const uint32_t setup = REX_LOAD_U32(kGameSetup);
  uint32_t uniform = VCall(ctx, base, setup, 20, side);
  if (VCall(ctx, base, setup, 12, side) >= kCustomTeams) {
    if (const uint32_t jersey = KitJersey(ctx, base, uniform)) uniform = jersey;
  }
  PPCContext c = ctx;
  c.r3.u64 = uniform;
  sub_82478EB8(c, base);
  ctx.r3.u64 = c.r3.u64;
}


// --- HUT online: the club's share both consoles agree on ----------------------------------
// sub_82F7A7E8(&stadium, &flag, &share, local) hands out a club's stadium and a share (0..1,
// a club percentage over 100) for the game: the local club's computed (sub_82FDCB58), the
// online opponent's as its console sent it (+60 / +64 / +68 of its record). The sender
// (sub_82F7B0E0) sends the share as int(share * 100), truncated, so a share that isn't exact
// in floats arrives one lower (30% is 0.29999998 here, sent as 29): the consoles set up the
// game with different shares. (The opening faceoff desync was the clubs' line chemistry,
// below; this is one difference less.) Online the game's local club's share (the call
// without `local`, which
// sub_82F76A38 sends to the local club) is now the one its opponent gets; the sender's own
// call (`local` set) keeps the computed share, or it would send one lower again.
REX_EXTERN(__imp__sub_82F7A7E8);
extern "C" REX_FUNC(sub_82F7A7E8) {
  const uint32_t share = ctx.r5.u32;
  bool game_local = false;
  if ((ctx.r6.u32 & 0xFF) == 0) {
    PPCContext c = ctx;
    sub_82F76A38(c, base);
    game_local = c.r3.u32 == 0;
  }
  __imp__sub_82F7A7E8(ctx, base);
  if (!game_local || !g_in_game.load()) return;
  const uint32_t bits = REX_LOAD_U32(share);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  const float sent = float(int32_t(value * 100.0f)) * 0.01f;  // as sub_82F7B0E0 sends it
  uint32_t sent_bits;
  std::memcpy(&sent_bits, &sent, sizeof(sent_bits));
  REX_STORE_U32(share, sent_bits);
  REXLOG_INFO("[hut] the club's share {} is {} as its opponent has it", value, sent);
}

// --- HUT online: the clubs' line chemistry both consoles agree on ---------------------------
// A team's game record (38520 bytes) holds its lines twice: the lineup's (+38036) and the
// game's (+38268), 232 bytes each, the lines' chemistry at +72 (a count, then (line, value)
// pairs and their mean, 160 bytes). sub_82F82470(service, &chemistry, ..., team) works the
// game's out from the players again whenever the lines are looked at. For the online
// opponent's club it can only use what the pre-game packet (sub_82F7B0E0) carries, which is
// not all its owner's console uses: the defence pairs' and goalie's chemistry come out
// different (0.77 against its owner's 0.62), so do the goalies' ratings (sub_83502318: +1
// against -2), and the game falls out of sync at the opening faceoff. Any difference between
// the clubs, even a backup goalie, does it; two identical clubs don't. The packet does carry
// the club's lineup lines with its owner's chemistry (+132, the receiver's record +100, put
// into the club's +38036), so online the game's chemistry is the lineup's for both clubs:
// the same numbers on both consoles.
REX_EXTERN(__imp__sub_82F82470);
extern "C" REX_FUNC(sub_82F82470) {
  constexpr uint32_t kLineupLines = 38036, kGameLines = 38268, kChemistry = 72, kChemistrySize = 160;
  constexpr uint32_t kClub = 130000, kOnlineOpponent = 130001;
  const uint32_t chemistry = ctx.r4.u32, team = ctx.r6.u32;
  __imp__sub_82F82470(ctx, base);
  if (!g_in_game.load() || !team || chemistry != team + kGameLines + kChemistry) return;
  PPCContext c = ctx;
  sub_82FC9240(c, base);  // the HUT game's manager: its sides' teams at +48 / +52
  const uint32_t manager = c.r3.u32;
  if (!manager) return;
  const uint32_t home = REX_LOAD_U32(manager + 48), away = REX_LOAD_U32(manager + 52);
  if (!((home == kClub && away == kOnlineOpponent) || (home == kOnlineOpponent && away == kClub))) return;
  std::memmove(base + chemistry, base + team + kLineupLines + kChemistry, kChemistrySize);
}
