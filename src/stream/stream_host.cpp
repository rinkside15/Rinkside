// Host side of online play by streaming. See stream_host.h / stream_protocol.h.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// winsock2 must precede any <windows.h> pulled in by the SDK headers.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "src/stream/stream_host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/audio/conversion.h>
#include <rex/graphics/graphics_system.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/ui/presenter.h>

#include "src/stream/relay.h"
#include "src/stream/stream_protocol.h"
#include "src/stream/subprocess.h"

namespace nhl::stream {
namespace {

constexpr uint32_t kResendWindow = 4096;  // chunks kept for NACK resends (~4.5 MB)
constexpr uint32_t kXErrorSuccess = 0x0;

struct Chunk {
  uint32_t seq = UINT32_MAX;
  uint16_t size = 0;
  uint8_t data[sizeof(Header) + 4 + kMaxChunk];  // full datagram, ready to resend
};

struct Host {
  bool active = false;
  SOCKET sock = INVALID_SOCKET;
  RelayLink relay;  // enabled when the match runs through the match-server relay
  std::wstring ffmpeg;
  std::string forced_encoder;
  uint32_t kbps = 6000;

  // Guest connection (net thread writes, others read under mu).
  std::mutex mu;
  sockaddr_in guest{};
  bool has_guest = false;
  std::atomic<bool> streaming{false};
  std::chrono::steady_clock::time_point last_heard;

  // Latest guest pad.
  std::atomic<uint64_t> pad_bits{0};  // StreamPad packed in 8 bytes (+ 4 in pad_hi)
  std::atomic<uint32_t> pad_hi{0};
  std::atomic<uint32_t> pad_packet{0};

  // Encoder pipeline.
  Subprocess encoder;
  uint32_t width = 0, height = 0;
  std::mutex frame_mu;
  std::condition_variable frame_cv;
  std::vector<uint8_t> pending_frame;  // newest captured frame not yet encoded
  bool frame_ready = false;
  std::atomic<bool> encoder_running{false};

  // Sent chunks, for resends.
  std::mutex chunk_mu;
  std::vector<Chunk> chunks = std::vector<Chunk>(kResendWindow);
  uint32_t next_seq = 0;
};

Host h;
std::once_flag g_init_once;

uint32_t EnvU32(const char* name, uint32_t def) {
  const char* v = std::getenv(name);
  return (v && *v) ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : def;
}

// Every outgoing datagram goes through here: direct to the guest, or wrapped
// for the relay (which then is the only address we ever talk to).
void SendDatagram(const sockaddr_in& to, const uint8_t* data, size_t len) {
  if (h.relay.enabled()) {
    thread_local std::vector<uint8_t> wrapped;
    h.relay.Wrap(data, len, &wrapped);
    sendto(h.sock, reinterpret_cast<const char*>(wrapped.data()), int(wrapped.size()), 0,
           reinterpret_cast<const sockaddr*>(&h.relay.relay()), sizeof(sockaddr_in));
    return;
  }
  sendto(h.sock, reinterpret_cast<const char*>(data), int(len), 0,
         reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

void SendTo(const sockaddr_in& to, uint8_t type, const void* payload, size_t len) {
  uint8_t buf[sizeof(Header) + 1400];
  Header hd{kMagic, kVersion, type};
  std::memcpy(buf, &hd, sizeof(hd));
  if (len) std::memcpy(buf + sizeof(hd), payload, len);
  SendDatagram(to, buf, sizeof(hd) + len);
}

bool GuestAddr(sockaddr_in* out) {
  std::lock_guard<std::mutex> lock(h.mu);
  if (!h.has_guest) return false;
  *out = h.guest;
  return true;
}

// --- encoder ---------------------------------------------------------------

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::string EncoderArgs(const std::string& enc) {
  if (enc == "h264_nvenc") return "-preset p1 -tune ull -zerolatency 1 -rc cbr -aud 1";
  if (enc == "h264_amf") return "-usage ultralowlatency -quality speed -rc cbr";
  if (enc == "h264_qsv") return "-preset veryfast -look_ahead 0 -async_depth 1";
  if (enc == "h264_mf") return "-rate_control cbr -scenario display_remoting";
  return "-profile:v constrained_baseline";  // libopenh264
}

// Runs a one-frame test encode; true if this ffmpeg + GPU can use the encoder.
bool EncoderWorks(const std::string& enc) {
  std::wstring cmd = L"\"" + h.ffmpeg +
                     L"\" -hide_banner -loglevel error -f lavfi -i color=black:s=256x256 "
                     L"-frames:v 1 -c:v " + Widen(enc) + L" -f null -";
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                      nullptr, &si, &pi)) {
    return false;
  }
  DWORD code = 1;
  if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
  else TerminateProcess(pi.hProcess, 1);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return code == 0;
}

std::string PickEncoder() {
  if (!h.forced_encoder.empty()) return h.forced_encoder;
  for (const char* enc : {"h264_nvenc", "h264_amf", "h264_qsv", "h264_mf", "libopenh264"}) {
    if (EncoderWorks(enc)) return enc;
    REXLOG_INFO("[stream] encoder {} unavailable", enc);
  }
  return {};
}

void SendChunk(const uint8_t* data, size_t size) {
  sockaddr_in to;
  bool have = GuestAddr(&to);
  std::lock_guard<std::mutex> lock(h.chunk_mu);
  Chunk& c = h.chunks[h.next_seq % kResendWindow];
  c.seq = h.next_seq++;
  Header hd{kMagic, kVersion, kVideo};
  std::memcpy(c.data, &hd, sizeof(hd));
  std::memcpy(c.data + sizeof(hd), &c.seq, 4);
  std::memcpy(c.data + sizeof(hd) + 4, data, size);
  c.size = static_cast<uint16_t>(sizeof(hd) + 4 + size);
  if (have) SendDatagram(to, c.data, c.size);
}

void ReaderThread() {
  std::vector<uint8_t> buf(kMaxChunk);
  for (;;) {
    size_t n = h.encoder.Read(buf.data(), buf.size());
    if (!n) break;
    SendChunk(buf.data(), n);
  }
  REXLOG_WARN("[stream] encoder output ended");
  h.encoder_running = false;
}

void WriterThread() {
  std::vector<uint8_t> frame;
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(h.frame_mu);
      h.frame_cv.wait(lock, [] { return h.frame_ready || !h.encoder_running; });
      if (!h.encoder_running) break;
      frame.swap(h.pending_frame);
      h.frame_ready = false;
    }
    if (!h.encoder.Write(frame.data(), frame.size())) break;
  }
  h.encoder_running = false;
}

bool StartEncoder(uint32_t width, uint32_t height) {
  std::string enc = PickEncoder();
  if (enc.empty()) {
    REXLOG_ERROR("[stream] no working H.264 encoder in {}", std::filesystem::path(h.ffmpeg).string());
    return false;
  }
  char size[32];
  std::snprintf(size, sizeof(size), "%ux%u", width, height);
  std::string args = std::string("-hide_banner -loglevel error -f rawvideo -pix_fmt rgba -s ") +
                     size + " -r 30 -i - -an -c:v " + enc + " " + EncoderArgs(enc) +
                     " -pix_fmt yuv420p -g 60 -bf 0 -b:v " + std::to_string(h.kbps) +
                     "k -maxrate " + std::to_string(h.kbps) + "k -bufsize " +
                     std::to_string(h.kbps / 4) + "k -f h264 -";
  if (!h.encoder.Start(L"\"" + h.ffmpeg + L"\" " + Widen(args))) {
    REXLOG_ERROR("[stream] could not start ffmpeg");
    return false;
  }
  h.width = width;
  h.height = height;
  h.encoder_running = true;
  std::thread(ReaderThread).detach();
  std::thread(WriterThread).detach();
  REXLOG_INFO("[stream] encoding {}x{} with {} at {} kbps", width, height, enc, h.kbps);
  return true;
}

// --- network ---------------------------------------------------------------

void HandlePacket(const uint8_t* buf, int len, const sockaddr_in& from) {
  if (len < int(sizeof(Header))) return;
  Header hd;
  std::memcpy(&hd, buf, sizeof(hd));
  if (hd.magic != kMagic || hd.version != kVersion) return;
  const uint8_t* p = buf + sizeof(hd);
  const int n = len - int(sizeof(hd));

  {
    // Only one guest at a time: ignore strangers while someone is connected.
    std::lock_guard<std::mutex> lock(h.mu);
    bool same = h.has_guest && from.sin_addr.s_addr == h.guest.sin_addr.s_addr &&
                from.sin_port == h.guest.sin_port;
    if (h.has_guest && !same && hd.type != kHello) return;
    if (h.has_guest && !same && hd.type == kHello &&
        std::chrono::steady_clock::now() - h.last_heard < std::chrono::seconds(5)) {
      return;  // seat taken
    }
    if (same || hd.type == kHello) h.last_heard = std::chrono::steady_clock::now();
  }

  switch (hd.type) {
    case kHello: {
      char name[33] = {};
      std::memcpy(name, p, std::min(n, 32));
      bool fresh;
      {
        std::lock_guard<std::mutex> lock(h.mu);
        fresh = !h.has_guest || h.guest.sin_addr.s_addr != from.sin_addr.s_addr ||
                h.guest.sin_port != from.sin_port;
        h.guest = from;
        h.has_guest = true;
      }
      if (fresh) {
        char ip[64];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        REXLOG_INFO("[stream] guest '{}' joined from {}:{}", name, ip, ntohs(from.sin_port));
      }
      h.streaming = true;
      if (h.width) {
        Welcome w{uint16_t(h.width), uint16_t(h.height), 30};
        SendTo(from, kWelcome, &w, sizeof(w));
      }
      break;
    }
    case kNack: {
      if (n < 2) return;
      uint16_t count;
      std::memcpy(&count, p, 2);
      count = std::min<uint16_t>(count, uint16_t((n - 2) / 4));
      std::lock_guard<std::mutex> lock(h.chunk_mu);
      for (uint16_t i = 0; i < count; ++i) {
        uint32_t seq;
        std::memcpy(&seq, p + 2 + i * 4, 4);
        const Chunk& c = h.chunks[seq % kResendWindow];
        if (c.seq != seq) continue;  // evicted; the client will resync at a keyframe
        SendDatagram(from, c.data, c.size);
      }
      break;
    }
    case kInput: {
      if (n < 4 + int(sizeof(StreamPad))) return;
      uint32_t seq;
      std::memcpy(&seq, p, 4);
      if (seq <= h.pad_packet.load() && seq + 1000 > h.pad_packet.load()) return;  // stale
      uint8_t raw[12];
      std::memcpy(raw, p + 4, 12);
      uint64_t lo;
      uint32_t hi;
      std::memcpy(&lo, raw, 8);
      std::memcpy(&hi, raw + 8, 4);
      h.pad_bits = lo;
      h.pad_hi = hi;
      h.pad_packet = seq;
      break;
    }
    case kPing:
      if (n >= 8) SendTo(from, kPong, p, 8);
      break;
    case kBye: {
      std::lock_guard<std::mutex> lock(h.mu);
      h.has_guest = false;
      h.streaming = false;
      h.pad_bits = 0;
      h.pad_hi = 0;
      REXLOG_INFO("[stream] guest left");
      break;
    }
  }
}

void NetThread() {
  for (;;) {
    uint8_t buf[2048];
    sockaddr_in from{};
    int fl = sizeof(from);
    int len = recvfrom(h.sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                       reinterpret_cast<sockaddr*>(&from), &fl);
    if (len == SOCKET_ERROR) {
      if (WSAGetLastError() == WSAECONNRESET) continue;  // ICMP from a gone guest
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    if (h.relay.enabled()) {
      const uint8_t* inner;
      size_t inner_len;
      if (!h.relay.Unwrap(buf, size_t(len), &inner, &inner_len) || !inner_len) continue;
      HandlePacket(inner, int(inner_len), h.relay.relay());
    } else {
      HandlePacket(buf, len, from);
    }
    // Drop a guest that went silent (client sends input at ~60 Hz).
    std::lock_guard<std::mutex> lock(h.mu);
    if (h.has_guest && std::chrono::steady_clock::now() - h.last_heard > std::chrono::seconds(10)) {
      h.has_guest = false;
      h.streaming = false;
      h.pad_bits = 0;
      h.pad_hi = 0;
      REXLOG_WARN("[stream] guest timed out");
    }
  }
}

void InitImpl() {
  const char* mode = std::getenv("NHL_STREAM");
  if (!mode || std::string(mode) != "host") return;
  uint16_t port = static_cast<uint16_t>(EnvU32("NHL_STREAM_PORT", kDefaultPort));
  h.kbps = EnvU32("NHL_STREAM_KBPS", 6000);
  if (const char* e = std::getenv("NHL_STREAM_ENCODER")) h.forced_encoder = e;
  if (const char* f = std::getenv("NHL_STREAM_FFMPEG")) {
    h.ffmpeg = Widen(f);
  } else {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    h.ffmpeg = (std::filesystem::path(exe).parent_path() / L"ffmpeg.exe").wstring();
  }
  if (!std::filesystem::exists(h.ffmpeg)) {
    REXLOG_ERROR("[stream] ffmpeg.exe not found next to the game; streaming disabled");
    return;
  }

  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
  h.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int sndbuf = 4 << 20;
  setsockopt(h.sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndbuf), sizeof(sndbuf));
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_ANY);
  // Relayed match (set by the launcher from the match server's answer):
  //   NHL_STREAM_RELAY=<host:port> NHL_STREAM_MATCH=<16 hex> NHL_STREAM_KEY=<32 hex>
  const char* relay = std::getenv("NHL_STREAM_RELAY");
  if (relay && *relay) {
    sockaddr_in relay_addr{};
    const char* match = std::getenv("NHL_STREAM_MATCH");
    const char* key = std::getenv("NHL_STREAM_KEY");
    if (!ResolveHostPort(relay, 47800, &relay_addr) || !match || !key ||
        !h.relay.Configure(relay_addr, match, key, /*slot=*/0)) {
      REXLOG_ERROR("[stream] bad relay settings; streaming disabled");
      return;
    }
    port = 0;  // only the relay talks to us
  }
  local.sin_port = htons(port);
  if (bind(h.sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
    REXLOG_ERROR("[stream] cannot bind UDP port {}; streaming disabled", port);
    return;
  }
  h.active = true;
  std::thread(NetThread).detach();
  if (h.relay.enabled()) {
    // Keepalives register our address with the relay until the guest arrives.
    std::thread([] {
      for (;;) {
        SendDatagram(h.relay.relay(), nullptr, 0);
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
    }).detach();
    REXLOG_INFO("[stream] hosting via relay {} ({} kbps)", relay, h.kbps);
  } else {
    REXLOG_INFO("[stream] hosting on UDP port {} ({} kbps)", port, h.kbps);
  }
}

}  // namespace

void Init() { std::call_once(g_init_once, InitImpl); }

bool Active() { return h.active; }

void OnFrame() {
  if (!h.active || !h.streaming) return;
  auto* gs = static_cast<rex::graphics::GraphicsSystem*>(
      REX_KERNEL_STATE()->emulator()->graphics_system());
  auto* presenter = gs ? gs->presenter() : nullptr;
  rex::ui::RawImage img;
  if (!presenter || !presenter->CaptureGuestOutput(img) || !img.width || !img.height) return;

  if (!h.encoder_running) {
    if (h.width && (img.width != h.width || img.height != h.height)) h.width = 0;
    static auto last_try = std::chrono::steady_clock::time_point{};
    if (std::chrono::steady_clock::now() - last_try < std::chrono::seconds(5)) return;
    last_try = std::chrono::steady_clock::now();
    h.encoder.Stop();
    if (!StartEncoder(img.width, img.height)) return;
    sockaddr_in to;
    if (GuestAddr(&to)) {
      Welcome w{uint16_t(h.width), uint16_t(h.height), 30};
      SendTo(to, kWelcome, &w, sizeof(w));
    }
  }
  if (img.width != h.width || img.height != h.height) return;  // resize mid-stream: skip

  std::vector<uint8_t> frame(size_t(img.width) * img.height * 4);
  for (uint32_t y = 0; y < img.height; ++y) {
    std::memcpy(frame.data() + size_t(y) * img.width * 4, img.data.data() + size_t(y) * img.stride,
                size_t(img.width) * 4);
  }
  {
    std::lock_guard<std::mutex> lock(h.frame_mu);
    h.pending_frame.swap(frame);  // replaces an unencoded older frame: never queue up lag
    h.frame_ready = true;
  }
  h.frame_cv.notify_one();
}

// Game audio for the guest: each 256-sample frame the guest hands to the
// audio driver (6 channels, sequential big-endian float), downmixed to
// interleaved stereo s16 and sent unreliably (a lost frame is a 5 ms glitch).
void OnAudioFrame(const uint8_t* base, uint32_t samples_ptr) {
  if (!h.active || !h.streaming || !samples_ptr) return;
  sockaddr_in to;
  if (!GuestAddr(&to)) return;
  float stereo[kAudioFrameSamples * 2];
  rex::audio::conversion::sequential_6_BE_to_interleaved_2_LE(
      stereo, reinterpret_cast<const float*>(base + samples_ptr), kAudioFrameSamples);
  uint8_t payload[4 + kAudioFrameSamples * 2 * 2];
  static std::atomic<uint32_t> seq{0};
  uint32_t s = seq++;
  std::memcpy(payload, &s, 4);
  int16_t* pcm = reinterpret_cast<int16_t*>(payload + 4);
  for (uint32_t i = 0; i < kAudioFrameSamples * 2; ++i) {
    pcm[i] = int16_t(std::clamp(stereo[i], -1.0f, 1.0f) * 32767.0f);
  }
  SendTo(to, kAudio, payload, sizeof(payload));
}

bool IsRemoteUser(uint32_t user_index) {
  if (!h.active || user_index != 1) return false;
  std::lock_guard<std::mutex> lock(h.mu);
  return h.has_guest;
}

bool GetRemoteState(uint32_t user_index, rex::input::X_INPUT_STATE* out, uint32_t* result) {
  if (!IsRemoteUser(user_index)) return false;
  uint8_t raw[12];
  uint64_t lo = h.pad_bits.load();
  uint32_t hi = h.pad_hi.load();
  std::memcpy(raw, &lo, 8);
  std::memcpy(raw + 8, &hi, 4);
  StreamPad pad;
  std::memcpy(&pad, raw, sizeof(pad));
  std::memset(out, 0, sizeof(*out));
  out->packet_number = h.pad_packet.load();
  out->gamepad.buttons = pad.buttons;
  out->gamepad.left_trigger = pad.left_trigger;
  out->gamepad.right_trigger = pad.right_trigger;
  out->gamepad.thumb_lx = pad.thumb_lx;
  out->gamepad.thumb_ly = pad.thumb_ly;
  out->gamepad.thumb_rx = pad.thumb_rx;
  out->gamepad.thumb_ry = pad.thumb_ry;
  *result = kXErrorSuccess;
  return true;
}

}  // namespace nhl::stream

namespace rex::kernel::xboxkrnl {
u32 XAudioSubmitRenderDriverFrame_entry(mapped_void driver_ptr, mapped_void samples_ptr);
}

// Tap the guest's mixed audio for the stream, then submit as usual.
REX_HOOK_RAW(__imp__XAudioSubmitRenderDriverFrame) {
  nhl::stream::OnAudioFrame(base, ctx.r4.u32);
  rex::ppc::HostToGuestFunction<&rex::kernel::xboxkrnl::XAudioSubmitRenderDriverFrame_entry>(ctx, base);
}
