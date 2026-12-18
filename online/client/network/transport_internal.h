#pragma once

// Private boundary between the tunnel, socket hooks and Live services.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdint>
#include <string>

#include "online/client/network/online.h"

namespace nhl::online::detail {
struct Config {
  bool enabled = false;
  int trace = 0;
  uint32_t server = 0;  // network order
  uint32_t local = 0;   // network order: this console's own address (LocalAddr: the tunnel's, once it has one)
  bool pinned = false;
  uint32_t bind = 0;    // NHL_ONLINE_IP: sockets bound to INADDR_ANY bind here
  SOCKET tunnel = INVALID_SOCKET;  // NHL_ONLINE_TUNNEL, connected (see JoinTunnel)
};

const Config& Cfg();
std::string IpStr(uint32_t net);
uint64_t TunnelXuid();
inline bool Tunneled() { return Cfg().tunnel != INVALID_SOCKET; }

void StartTunnelReceiver();
void OnTunnelWelcome(const char* p, int n);
void DeliverTunnelDatagram(uint32_t ip, uint16_t port, uint16_t dport, const char* data, int n);
void TunnelSend(uint8_t kind, const void* body, size_t len);
void OnTunnelLive(const char* p, int n);
void OnSessionRequest(uint8_t* base, uint32_t msg, uint32_t buffer);
void ResolvePeer(uint32_t ip);
void ResetPeer(bool end_game);
void FillXnAddr(uint8_t* x);
bool IsLoopbackOrAny(uint32_t net);
}  // namespace nhl::online::detail
