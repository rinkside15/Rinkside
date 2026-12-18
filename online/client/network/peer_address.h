#pragma once

#include <cstdint>

namespace nhl::online {

// Addresses are in network byte order, as received by Winsock.
inline bool ShouldLearnDatagramPeer(uint32_t source, uint32_t local, uint32_t server, uint32_t loopback) {
  return source && source != local && source != server && source != loopback;
}

}  // namespace nhl::online
