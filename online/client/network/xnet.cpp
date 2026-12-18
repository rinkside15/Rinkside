#include "online/client/network/live_imports.h"
#include <random>
#include <atomic>
#include <rex/system/xenumerator.h>
#include "shared/diagnostics/dev_watch.h"

using nhl::online::detail::Cfg;
using nhl::online::detail::IpStr;
using nhl::online::detail::SignalEvent;
using nhl::online::detail::TraceCaller;
using nhl::online::detail::IsLoopbackOrAny;
using nhl::online::detail::ResolvePeer;

using nhl::guest::StackArg;
using nhl::guest::GuestAlloc;
using nhl::guest::StoreBE16;
using nhl::guest::StoreBE32;

using nhl::online::LocalAddr;

namespace nhl::online::detail {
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
}  // namespace nhl::online::detail

using nhl::online::detail::Identity;
using nhl::online::detail::IsOurXnAddr;
using nhl::online::detail::FillXnAddr;
using nhl::online::detail::kXnAddrStatic;
using nhl::online::detail::kXnAddrGateway;
using nhl::online::detail::kXnAddrDns;
using nhl::online::detail::kXnAddrOnline;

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
        ResolvePeer(ip);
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
