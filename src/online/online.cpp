// Xbox Live emulation for the game's native online mode (see online.h).
//
// Every hook here overrides a guest import the SDK implements as a stub or as
// "offline". With NHL_ONLINE unset each one chains straight to the SDK's own
// export in rexruntime (looked up by name: the DLL exports every symbol, and
// our definition shadows it only for the guest dispatch table).

#include "src/online/online.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xenumerator.h>
#include <rex/system/xevent.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

namespace nhl::online {
namespace {

struct Config {
  bool enabled = false;
  int trace = 0;
  uint32_t server = 0;  // network order
  uint32_t local = 0;   // network order
  bool pinned = false;
};

uint32_t ParseIp(const char* s) {
  in_addr a{};
  return (s && *s && inet_pton(AF_INET, s, &a) == 1) ? a.s_addr : 0;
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

const Config& Cfg() {
  static const Config c = [] {
    Config c;
    const char* on = std::getenv("NHL_ONLINE");
    if (!on || !*on || std::strcmp(on, "0") == 0) return c;
    c.enabled = true;
    if (const char* t = std::getenv("NHL_ONLINE_TRACE")) c.trace = std::atoi(t);
    c.server = ParseIp(std::getenv("NHL_ONLINE_SERVER"));
    if (!c.server) c.server = htonl(INADDR_LOOPBACK);
    c.local = ParseIp(std::getenv("NHL_ONLINE_IP"));
    c.pinned = c.local != 0;
    if (!c.local) c.local = PrimaryLanIp();
    REXLOG_INFO("[online] enabled: server {} local {}{}", IpStr(c.server), IpStr(c.local),
                c.pinned ? " (pinned)" : "");
    return c;
  }();
  return c;
}

}  // namespace

bool Enabled() { return Cfg().enabled; }
bool Trace() { return Cfg().trace > 0; }
uint32_t ServerAddr() { return Cfg().server; }
uint32_t LocalAddr() { return Cfg().local; }
bool PinnedLocalAddr() { return Cfg().pinned; }

uint64_t OnlineXuid(uint64_t offline_xuid) {
  return 0x0009000000000000ull | (offline_xuid & 0x0000FFFFFFFFFFFFull);
}

}  // namespace nhl::online

namespace {

using nhl::online::Cfg;
using nhl::online::IpStr;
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
void StoreBE16(uint8_t* p, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(p, &v, 2);
}
uint32_t StackArg(PPCContext& ctx, uint8_t* base, int index) {
  // Args past r10 live in the caller's parameter save area (low word of each
  // 8-byte slot), starting with the 9th at r1+0x54.
  return LoadBE32(base + ctx.r1.u32 + 0x54 + (index - 8) * 8);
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
    mix(Cfg().local);
    if (const char* n = std::getenv("NHL_PROFILE_NAME")) {
      for (const char* c = n; *c; ++c) mix(uint8_t(*c));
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
  const uint32_t ip = Cfg().local;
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
NHL_TRACE_IMPORT(NetDll_socket, 1)
NHL_TRACE_IMPORT(NetDll_closesocket, 1)
NHL_SOCKET_IMPORT(NetDll_shutdown, 1)
NHL_SOCKET_IMPORT(NetDll_setsockopt, 1)
NHL_SOCKET_IMPORT(NetDll_getsockopt, 1)
NHL_SOCKET_IMPORT(NetDll_ioctlsocket, 2)
NHL_SOCKET_IMPORT(NetDll_listen, 1)
NHL_SOCKET_IMPORT(NetDll_accept, 2)
NHL_SOCKET_IMPORT(NetDll_getsockname, 1)
NHL_SOCKET_IMPORT(NetDll_getpeername, 1)
NHL_SOCKET_IMPORT(NetDll_select, 2)
NHL_SOCKET_IMPORT(NetDll_recv, 2)
NHL_SOCKET_IMPORT(NetDll_recvfrom, 2)
NHL_SOCKET_IMPORT(NetDll_send, 2)
NHL_TRACE_IMPORT(NetDll_WSARecv, 2)
NHL_TRACE_IMPORT(NetDll_WSARecvFrom, 2)
NHL_TRACE_IMPORT(NetDll_WSAGetOverlappedResult, 2)
NHL_TRACE_IMPORT(NetDll_XNetDnsRelease, 1)
NHL_TRACE_IMPORT(NetDll_XNetQosListen, 1)
NHL_TRACE_IMPORT(NetDll_XNetQosRelease, 1)
NHL_TRACE_IMPORT(XMsgStartIORequest, 1)
NHL_TRACE_IMPORT(XMsgStartIORequestEx, 1)
NHL_TRACE_IMPORT(XMsgInProcessCall, 1)
NHL_TRACE_IMPORT(XMsgCancelIORequest, 1)
NHL_TRACE_IMPORT(XamShowSigninUI, 1)
NHL_TRACE_IMPORT(XamShowMessageBoxUI, 1)
NHL_TRACE_IMPORT(XamShowMessageBoxUIEx, 1)
NHL_TRACE_IMPORT(XamUserAreUsersFriends, 1)
NHL_TRACE_IMPORT(XamUserGetMembershipTierFromXUID, 1)
NHL_TRACE_IMPORT(XamUserGetOnlineCountryFromXUID, 1)
NHL_TRACE_IMPORT(XexCheckExecutablePrivilege, 1)

// sendto/connect: also log the destination (guest sockaddr_in: be16 family,
// be16 port, in_addr).
REX_HOOK_RAW(__imp__NetDll_connect) {
  NHL_SDK(NetDll_connect);
  const uint32_t sock = ctx.r4.u32, name = ctx.r5.u32;
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  if (Cfg().trace && name) {
    const uint8_t* sa = base + name;
    uint32_t ip;
    std::memcpy(&ip, sa + 4, 4);
    REXLOG_INFO("[online] connect(sock {:08X}, {}:{}) -> {:08X}", sock, IpStr(ip),
                (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}

REX_HOOK_RAW(__imp__NetDll_sendto) {
  NHL_SDK(NetDll_sendto);
  const uint32_t sock = ctx.r4.u32, len = ctx.r6.u32, to = ctx.r8.u32;
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  if (Cfg().trace >= 2 && to) {
    const uint8_t* sa = base + to;
    uint32_t ip;
    std::memcpy(&ip, sa + 4, 4);
    REXLOG_INFO("[online] sendto(sock {:08X}, {} bytes, {}:{}) -> {:08X}", sock, len, IpStr(ip),
                (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}

REX_HOOK_RAW(__imp__NetDll_WSASendTo) {
  NHL_SDK(NetDll_WSASendTo);
  const uint32_t sock = ctx.r4.u32, to = ctx.r9.u32;
  CallSdk();
  if (Cfg().trace >= 2 && to) {
    const uint8_t* sa = base + to;
    uint32_t ip;
    std::memcpy(&ip, sa + 4, 4);
    REXLOG_INFO("[online] WSASendTo(sock {:08X}, {}:{}) -> {:08X}", sock, IpStr(ip),
                (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}

// bind(caller, s, sockaddr_in*, len): with a pinned local address, INADDR_ANY
// binds to it so each local copy owns its own address.
REX_HOOK_RAW(__imp__NetDll_bind) {
  NHL_SDK(NetDll_bind);
  const uint32_t sock = ctx.r4.u32, name = ctx.r5.u32;
  uint8_t* sa = name ? base + name : nullptr;
  uint32_t orig_ip = 0;
  if (sa) std::memcpy(&orig_ip, sa + 4, 4);
  const bool swap = Cfg().enabled && Cfg().pinned && sa && orig_ip == 0;
  if (swap) std::memcpy(sa + 4, &Cfg().local, 4);
  WSASetLastError(0);
  CallSdk();
  ForwardWsaError(ctx, base, WSAGetLastError());
  if (swap) std::memcpy(sa + 4, &orig_ip, 4);
  if (Cfg().trace && sa) {
    REXLOG_INFO("[online] bind(sock {:08X}, {}:{}) -> {:08X}", sock,
                IpStr(swap ? Cfg().local : orig_ip), (sa[2] << 8) | sa[3], ctx.r3.u32);
  }
}

// DWORD XNetGetTitleXnAddr(caller, XNADDR*)
REX_HOOK_RAW(__imp__NetDll_XNetGetTitleXnAddr) {
  NHL_SDK(NetDll_XNetGetTitleXnAddr);
  if (!Cfg().enabled) return CallSdk();
  if (ctx.r4.u32) FillXnAddr(base + ctx.r4.u32);
  ctx.r3.u64 = kXnAddrStatic | kXnAddrGateway | kXnAddrDns | kXnAddrOnline;
  if (Cfg().trace > 1) REXLOG_INFO("[online] XNetGetTitleXnAddr -> {}", IpStr(Cfg().local));
}

// int XNetXnAddrToInAddr(caller, const XNADDR*, const XNKID*, IN_ADDR*)
REX_HOOK_RAW(__imp__NetDll_XNetXnAddrToInAddr) {
  NHL_SDK(NetDll_XNetXnAddrToInAddr);
  if (!Cfg().enabled) return CallSdk();
  const uint8_t* xna = ctx.r4.u32 ? base + ctx.r4.u32 : nullptr;
  uint32_t ip = 0;
  if (xna) {
    if (IsOurXnAddr(xna)) {
      ip = Cfg().local;
    } else {
      std::memcpy(&ip, xna + 4, 4);  // inaOnline
      if (!ip) std::memcpy(&ip, xna, 4);
    }
  }
  if (ctx.r6.u32) std::memcpy(base + ctx.r6.u32, &ip, 4);
  if (Cfg().trace) REXLOG_INFO("[online] XNetXnAddrToInAddr -> {}", IpStr(ip));
  ctx.r3.u64 = ip ? 0 : 0x2726;  // WSAEINVAL
}

// int XNetServerToInAddr(caller, IN_ADDR ina, DWORD service_id, IN_ADDR* out)
REX_HOOK_RAW(__imp__NetDll_XNetServerToInAddr) {
  if (!Cfg().enabled) {
    ctx.r3.u64 = 0x2726;
    return;
  }
  const uint32_t ina = ctx.r4.u32, svc = ctx.r5.u32;
  if (ctx.r6.u32) std::memcpy(base + ctx.r6.u32, &Cfg().server, 4);
  if (Cfg().trace)
    REXLOG_INFO("[online] XNetServerToInAddr({:08X}, svc {:08X}) -> {}", ina, svc,
                IpStr(Cfg().server));
  ctx.r3.u64 = 0;
}

REX_HOOK_RAW(__imp__NetDll_XNetConnect) {
  if (Cfg().trace) REXLOG_INFO("[online] XNetConnect({})", IpStr(std::byteswap(ctx.r4.u32)));
  (void)base;
  ctx.r3.u64 = 0;
}

// XNET_CONNECT_STATUS_CONNECTED
REX_HOOK_RAW(__imp__NetDll_XNetGetConnectStatus) {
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
  if (Cfg().trace) REXLOG_INFO("[online] XamUserCheckPrivilege(user {}, priv {})", user, priv);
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

// --- Diagnostic: DirtySock NetConn state (NHL_ONLINE_TRACE >= 1) -------------
// sub_825783C0 is NetConn's per-frame update (r3 = NetConn ref; +400 is its
// connect state, +404 the XNetGetTitleXnAddr status, +408 the 'conn' status).
// Log every word of the ref that changes, muting words that change constantly
// (timers), so the step the EA connect stalls on shows up in the log.
REX_EXTERN(__imp__sub_825783C0);
extern "C" REX_FUNC(sub_825783C0) {
  const uint32_t ref = ctx.r3.u32;
  __imp__sub_825783C0(ctx, base);
  if (!Cfg().enabled || !Cfg().trace || !ref) return;
  constexpr uint32_t kWords = 0x600 / 4;
  static uint32_t last_ref = 0;
  static uint32_t prev[kWords];
  static uint16_t changes[kWords];
  const uint8_t* p = base + ref;
  if (ref != last_ref) {
    last_ref = ref;
    for (uint32_t i = 0; i < kWords; ++i) prev[i] = LoadBE32(p + i * 4), changes[i] = 0;
    REXLOG_INFO("[netconn] ref {:08X} state {} xnaddr {:08X} conn {:08X}", ref,
                prev[400 / 4], prev[404 / 4], prev[408 / 4]);
    return;
  }
  for (uint32_t i = 0; i < kWords; ++i) {
    const uint32_t v = LoadBE32(p + i * 4);
    if (v == prev[i]) continue;
    if (++changes[i] <= 24)
      REXLOG_INFO("[netconn] +{:03X} {:08X} -> {:08X}{}", i * 4, prev[i], v,
                  changes[i] == 24 ? " (muted)" : "");
    prev[i] = v;
  }
}

// --- OSDK roster check -------------------------------------------------------
// Online versus requires "the latest roster": the game fetches
// fetchClientConfig("OSDK_ROSTER") and sub_831E74F8(checker, url, ver, csum)
// returns 1 when the server's version equals the roster the game holds
// (otherwise it offers a roster download that we have no file for). Every
// recomp player runs the same shipped roster, so online it is always current.
REX_EXTERN(__imp__sub_831E74F8);
extern "C" REX_FUNC(sub_831E74F8) {
  const uint32_t sp = ctx.r1.u32 - 176, ver = ctx.r5.u32;
  __imp__sub_831E74F8(ctx, base);
  if (!Cfg().enabled) return;
  if (Cfg().trace)
    REXLOG_INFO("[online] roster check: server '{}' local '{}' -> {}",
                ver ? reinterpret_cast<const char*>(base + ver) : "",
                reinterpret_cast<const char*>(base + sp + 80), ctx.r3.u32);
  ctx.r3.u64 = 1;
}
