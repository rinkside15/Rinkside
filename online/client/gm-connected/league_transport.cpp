#include "online/client/network/live_imports.h"
#include <mutex>
#include <unordered_set>
#include <cstdlib>
#include "online/client/gm-connected/gmc32.h"

using nhl::online::detail::Cfg;
using nhl::online::detail::IpStr;
using nhl::online::detail::ForwardWsaError;
using nhl::online::detail::TraceCall;
using nhl::online::detail::IsLoopbackOrAny;

using nhl::guest::GuestAlloc;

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
  std::string h = fmt::format("X-RinkSide-Xuid: {}\r\nX-RinkSide-Gmc: 32\r\n", nhl::online::detail::TunnelXuid());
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

namespace nhl::online::detail {
bool IsLoopbackOrAny(uint32_t net) {
  return net == 0 || (ntohl(net) >> 24) == 127;
}
}  // namespace nhl::online::detail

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
