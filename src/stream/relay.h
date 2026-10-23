// Match-server relay framing (tools/matchserver/matchserver.py), shared by the
// stream host and the stream client. When a match is relayed, every datagram
// a peer sends goes to the relay as
//
//   "NHLR" | match_id (8) | slot (1) | tag (8) | payload
//
// with tag = HMAC-SHA256(match_key, match_id | slot | payload)[:8]. The relay
// forwards it unchanged to the other slot; the receiver checks the tag with the
// same key, so neither the relay nor anyone else can inject packets. An empty
// payload is a keepalive that registers our address with the relay.
// Header-only (Win32 BCrypt), so the client can share it without the port.

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace nhl::stream {

class RelayLink {
 public:
  static constexpr size_t kHeader = 4 + 8 + 1 + 8;

  ~RelayLink() {
    if (hmac_alg_) BCryptCloseAlgorithmProvider(hmac_alg_, 0);
  }

  // match_id_hex: 16 hex chars, key_hex: 32 hex chars (as the match server hands out).
  bool Configure(const sockaddr_in& relay, const std::string& match_id_hex,
                 const std::string& key_hex, uint8_t slot) {
    relay_ = relay;
    slot_ = slot;
    if (!FromHex(match_id_hex, match_id_, 8) || !FromHex(key_hex, key_, 16)) return false;
    if (BCryptOpenAlgorithmProvider(&hmac_alg_, BCRYPT_SHA256_ALGORITHM, nullptr,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
      return false;
    }
    enabled_ = true;
    return true;
  }

  bool enabled() const { return enabled_; }
  const sockaddr_in& relay() const { return relay_; }

  // Wraps payload as our slot's relay datagram into out.
  void Wrap(const uint8_t* payload, size_t len, std::vector<uint8_t>* out) const {
    out->resize(kHeader + len);
    uint8_t* p = out->data();
    std::memcpy(p, "NHLR", 4);
    std::memcpy(p + 4, match_id_, 8);
    p[12] = slot_;
    Tag(slot_, payload, len, p + 13);
    if (len) std::memcpy(p + kHeader, payload, len);
  }

  // Validates a datagram from the relay (must come from the OTHER slot of our
  // match with a good tag). On success points *payload at the inner bytes.
  bool Unwrap(const uint8_t* data, size_t len, const uint8_t** payload, size_t* payload_len) const {
    if (len < kHeader || std::memcmp(data, "NHLR", 4) != 0) return false;
    if (std::memcmp(data + 4, match_id_, 8) != 0 || data[12] != uint8_t(1 - slot_)) return false;
    uint8_t expect[8];
    Tag(data[12], data + kHeader, len - kHeader, expect);
    if (std::memcmp(expect, data + 13, 8) != 0) return false;
    *payload = data + kHeader;
    *payload_len = len - kHeader;
    return true;
  }

 private:
  static bool FromHex(const std::string& hex, uint8_t* out, size_t n) {
    if (hex.size() != n * 2) return false;
    for (size_t i = 0; i < n; ++i) {
      unsigned v;
      if (std::sscanf(hex.c_str() + i * 2, "%2x", &v) != 1) return false;
      out[i] = uint8_t(v);
    }
    return true;
  }

  void Tag(uint8_t slot, const uint8_t* payload, size_t len, uint8_t out[8]) const {
    BCRYPT_HASH_HANDLE hash = nullptr;
    uint8_t digest[32] = {};
    BCryptCreateHash(hmac_alg_, &hash, nullptr, 0, const_cast<PUCHAR>(key_), sizeof(key_), 0);
    BCryptHashData(hash, const_cast<PUCHAR>(match_id_), 8, 0);
    BCryptHashData(hash, &slot, 1, 0);
    if (len) BCryptHashData(hash, const_cast<PUCHAR>(payload), ULONG(len), 0);
    BCryptFinishHash(hash, digest, sizeof(digest), 0);
    BCryptDestroyHash(hash);
    std::memcpy(out, digest, 8);
  }

  bool enabled_ = false;
  sockaddr_in relay_{};
  uint8_t match_id_[8] = {};
  uint8_t key_[16] = {};
  uint8_t slot_ = 0;
  BCRYPT_ALG_HANDLE hmac_alg_ = nullptr;
};

// "host:port" -> sockaddr_in (IPv4); false on failure.
inline bool ResolveHostPort(const std::string& spec, uint16_t default_port, sockaddr_in* out) {
  std::string host = spec;
  uint16_t port = default_port;
  if (auto colon = spec.rfind(':'); colon != std::string::npos) {
    host = spec.substr(0, colon);
    port = uint16_t(std::stoi(spec.substr(colon + 1)));
  }
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
  *out = *reinterpret_cast<sockaddr_in*>(res->ai_addr);
  out->sin_port = htons(port);
  freeaddrinfo(res);
  return true;
}

}  // namespace nhl::stream
