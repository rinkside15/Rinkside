// Host-streaming wire protocol, shared by the port (src/stream/stream_host.cpp)
// and the guest client (tools/streamclient). Online play runs ONE copy of the
// game on the host; the guest receives its video and sends back a controller,
// which the host feeds to the game as player 2. Nothing has to be deterministic.
//
// UDP, little-endian, every datagram = Header + payload.
//
//   client -> host  kHello    {char name[32]}                  join / keepalive
//   host -> client  kWelcome  {u16 width, u16 height, u8 fps}  accepted
//   host -> client  kVideo    {u32 seq} + H.264 Annex-B bytes  the encoder's byte
//                             stream cut into consecutive chunks; seq orders them
//   client -> host  kNack     {u16 count, u32 seq[count]}      resend these chunks
//   client -> host  kInput    {u32 seq, StreamPad}             latest pad, ~60 Hz
//   either          kPing     {u64 t}  /  kPong {u64 t}        round-trip time
//   either          kBye      {}
//   host -> client  kAudio    {u32 seq, s16 pcm[256 * 2]}      48 kHz stereo, one
//                             guest audio frame (5.33 ms) per datagram
//
// The video stream is a plain byte stream (no per-frame framing): the client
// feeds chunks to its decoder strictly in seq order. A chunk that can't be
// recovered (evicted from the host's resend window) makes the client discard
// bytes until the next SPS NAL (each keyframe starts with one) and resume there.

#pragma once

#include <cstdint>

namespace nhl::stream {

constexpr uint32_t kMagic = 0x534C484E;  // 'NHLS'
constexpr uint8_t kVersion = 1;
constexpr uint16_t kDefaultPort = 47710;
constexpr uint32_t kMaxChunk = 1100;  // video bytes per datagram (fits common MTUs)

enum Type : uint8_t {
  kHello = 1,
  kWelcome = 2,
  kVideo = 3,
  kNack = 4,
  kInput = 5,
  kPing = 6,
  kPong = 7,
  kBye = 8,
  kAudio = 9,
};

constexpr uint32_t kAudioRate = 48000;
constexpr uint32_t kAudioFrameSamples = 256;  // per channel, per guest audio frame

#pragma pack(push, 1)
struct Header {
  uint32_t magic;
  uint8_t version;
  uint8_t type;
};

// Same layout and meaning as the guest XINPUT_GAMEPAD, host-endian.
struct StreamPad {
  uint16_t buttons;
  uint8_t left_trigger;
  uint8_t right_trigger;
  int16_t thumb_lx;
  int16_t thumb_ly;
  int16_t thumb_rx;
  int16_t thumb_ry;
};

struct Welcome {
  uint16_t width;
  uint16_t height;
  uint8_t fps;
};
#pragma pack(pop)

static_assert(sizeof(Header) == 6);
static_assert(sizeof(StreamPad) == 12);

}  // namespace nhl::stream
