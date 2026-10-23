// NHL Legacy stream client: the guest side of online play by host streaming
// (protocol: src/stream/stream_protocol.h). Shows the host's game, sends this
// PC's controller back as player 2. Needs no game files.
//
//   nhlstream.exe --host <ip> [--port 47710] [--name <name>] [--ffmpeg <path>]
//   nhlstream.exe --relay <host:port> --match <hex> --key <hex> [--name <name>]
//     (relayed match from the match server; we are slot 1, the host slot 0)
//
// Video: chunks arrive with a sequence number; they're fed to an ffmpeg decoder
// strictly in order. Gaps are NACKed; a gap that isn't filled in time makes us
// skip ahead to the next keyframe (SPS NAL) instead of stalling.
// Controls: any SDL-supported gamepad, or keyboard (arrows = left stick,
// WASD = right stick, Space/Enter = A, Backspace = B, X = X, Y = Y,
// Q/E = LB/RB, Z/C = LT/RT, Tab = Back, Esc = Start).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "src/stream/relay.h"
#include "src/stream/stream_protocol.h"
#include "src/stream/subprocess.h"

using namespace nhl::stream;
using Clock = std::chrono::steady_clock;

namespace {

struct Options {
  std::string host;
  std::string relay, match, key;
  uint16_t port = kDefaultPort;
  std::string name = "guest";
  std::wstring ffmpeg;
};

SOCKET g_sock = INVALID_SOCKET;
sockaddr_in g_host{};
RelayLink g_relay;  // enabled for relayed matches
std::atomic<bool> g_quit{false};

// Stream geometry from kWelcome.
std::atomic<uint32_t> g_width{0}, g_height{0};

// Decoded frame handoff (decoder thread -> UI thread).
std::mutex g_frame_mu;
std::vector<uint8_t> g_frame;
bool g_frame_new = false;

std::atomic<double> g_rtt_ms{0};
std::atomic<uint64_t> g_frames_decoded{0};
std::atomic<uint64_t> g_audio_frames{0};
SDL_AudioStream* g_audio = nullptr;  // s16 stereo 48 kHz, fed from the network thread
std::atomic<uint64_t> g_bytes{0};

void Send(uint8_t type, const void* payload, size_t len) {
  uint8_t buf[sizeof(Header) + 1400];
  Header hd{kMagic, kVersion, type};
  std::memcpy(buf, &hd, sizeof(hd));
  if (len) std::memcpy(buf + sizeof(hd), payload, len);
  if (g_relay.enabled()) {
    thread_local std::vector<uint8_t> wrapped;
    g_relay.Wrap(buf, sizeof(hd) + len, &wrapped);
    sendto(g_sock, reinterpret_cast<const char*>(wrapped.data()), int(wrapped.size()), 0,
           reinterpret_cast<const sockaddr*>(&g_relay.relay()), sizeof(sockaddr_in));
    return;
  }
  sendto(g_sock, reinterpret_cast<const char*>(buf), int(sizeof(hd) + len), 0,
         reinterpret_cast<const sockaddr*>(&g_host), sizeof(g_host));
}

// ---------------------------------------------------------------- decoder --

class Decoder {
 public:
  explicit Decoder(std::wstring ffmpeg) : ffmpeg_(std::move(ffmpeg)) {}

  // (Re)starts for a frame size. Called from the network thread on kWelcome.
  void Configure(uint32_t w, uint32_t h) {
    if (w == w_ && h == h_ && running_) return;
    Stop();
    w_ = w;
    h_ = h;
    std::wstring cmd = L"\"" + ffmpeg_ +
                       L"\" -hide_banner -loglevel error -fflags nobuffer -flags low_delay "
                       L"-probesize 32 -analyzeduration 0 -f h264 -i - -f rawvideo "
                       L"-pix_fmt rgba -";
    if (!proc_.Start(cmd)) {
      std::fprintf(stderr, "cannot start ffmpeg decoder\n");
      return;
    }
    running_ = true;
    writer_ = std::thread([this] { WriteLoop(); });
    reader_ = std::thread([this] { ReadLoop(); });
  }

  void Feed(const uint8_t* data, size_t size) {
    std::lock_guard<std::mutex> lock(mu_);
    queue_.insert(queue_.end(), data, data + size);
    cv_.notify_one();
  }

  void Stop() {
    if (!running_) return;
    running_ = false;
    cv_.notify_all();
    proc_.Stop();
    if (writer_.joinable()) writer_.join();
    if (reader_.joinable()) reader_.join();
    queue_.clear();
  }

  ~Decoder() { Stop(); }

 private:
  void WriteLoop() {
    std::vector<uint8_t> out;
    while (running_) {
      {
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait(lock, [this] { return !queue_.empty() || !running_; });
        out.assign(queue_.begin(), queue_.end());
        queue_.clear();
      }
      if (!out.empty() && !proc_.Write(out.data(), out.size())) break;
    }
  }

  void ReadLoop() {
    std::vector<uint8_t> frame(size_t(w_) * h_ * 4);
    while (running_ && proc_.ReadExact(frame.data(), frame.size())) {
      std::lock_guard<std::mutex> lock(g_frame_mu);
      g_frame.swap(frame);
      g_frame_new = true;
      ++g_frames_decoded;
      frame.resize(size_t(w_) * h_ * 4);
    }
  }

  std::wstring ffmpeg_;
  Subprocess proc_;
  uint32_t w_ = 0, h_ = 0;
  std::atomic<bool> running_{false};
  std::thread writer_, reader_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<uint8_t> queue_;
};

// ------------------------------------------------------------ reassembly --

// Orders video chunks, NACKs gaps, and resyncs at the next SPS when a gap
// can't be filled. Network thread only.
class Reassembler {
 public:
  explicit Reassembler(Decoder& dec) : dec_(dec) {}

  void OnChunk(uint32_t seq, const uint8_t* data, size_t size) {
    if (!started_) {
      // Join mid-stream: wait for a keyframe start.
      next_ = seq;
      started_ = true;
      resync_ = true;
    }
    if (seq < next_) return;  // duplicate / resend we no longer need
    pending_.emplace(seq, std::vector<uint8_t>(data, data + size));
    Drain();
  }

  // Periodic: NACK missing chunks, give up on old gaps.
  void Tick() {
    if (pending_.empty()) return;
    const auto now = Clock::now();
    const uint32_t newest = pending_.rbegin()->first;
    std::vector<uint32_t> missing;
    for (uint32_t s = next_; s < newest && missing.size() < 200; ++s) {
      if (pending_.count(s)) continue;
      auto [it, inserted] = first_missed_.emplace(s, now);
      auto age = now - it->second;
      if (age > std::chrono::milliseconds(250)) {
        // Too late to help: skip ahead and resync at a keyframe.
        first_missed_.clear();
        next_ = pending_.begin()->first;
        resync_ = true;
        Drain();
        return;
      }
      auto& last = last_nack_[s];
      if (now - last > std::chrono::milliseconds(30)) {
        missing.push_back(s);
        last = now;
      }
    }
    if (!missing.empty()) {
      std::vector<uint8_t> p(2 + missing.size() * 4);
      uint16_t n = static_cast<uint16_t>(missing.size());
      std::memcpy(p.data(), &n, 2);
      std::memcpy(p.data() + 2, missing.data(), missing.size() * 4);
      Send(kNack, p.data(), p.size());
    }
  }

 private:
  void Drain() {
    for (auto it = pending_.find(next_); it != pending_.end(); it = pending_.find(next_)) {
      Deliver(it->second);
      first_missed_.erase(next_);
      last_nack_.erase(next_);
      pending_.erase(it);
      ++next_;
    }
  }

  void Deliver(const std::vector<uint8_t>& bytes) {
    size_t start = 0;
    if (resync_) {
      // Find 00 00 01 <SPS> (NAL type 7); a 4-byte start code's extra zero is
      // harmless to drop.
      carry_.insert(carry_.end(), bytes.begin(), bytes.end());
      for (size_t i = 0; i + 3 < carry_.size(); ++i) {
        if (carry_[i] == 0 && carry_[i + 1] == 0 && carry_[i + 2] == 1 &&
            (carry_[i + 3] & 0x1F) == 7) {
          dec_.Feed(carry_.data() + i, carry_.size() - i);
          carry_.clear();
          resync_ = false;
          return;
        }
      }
      if (carry_.size() > 8) carry_.erase(carry_.begin(), carry_.end() - 3);
      return;
    }
    dec_.Feed(bytes.data() + start, bytes.size() - start);
  }

  Decoder& dec_;
  bool started_ = false;
  bool resync_ = false;
  uint32_t next_ = 0;
  std::map<uint32_t, std::vector<uint8_t>> pending_;
  std::map<uint32_t, Clock::time_point> first_missed_;
  std::map<uint32_t, Clock::time_point> last_nack_;
  std::vector<uint8_t> carry_;
};

void NetThread(Decoder* dec) {
  Reassembler re(*dec);
  auto last_tick = Clock::now();
  while (!g_quit) {
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(g_sock, &rs);
    timeval tv{0, 5000};
    if (select(0, &rs, nullptr, nullptr, &tv) > 0) {
      for (;;) {
        uint8_t buf[2048];
        sockaddr_in from{};
        int fl = sizeof(from);
        int len = recvfrom(g_sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                           reinterpret_cast<sockaddr*>(&from), &fl);
        if (len == SOCKET_ERROR) break;
        const uint8_t* dg = buf;
        size_t dg_len = size_t(len);
        if (g_relay.enabled() && !g_relay.Unwrap(buf, size_t(len), &dg, &dg_len)) continue;
        if (dg_len < sizeof(Header)) continue;
        Header hd;
        std::memcpy(&hd, dg, sizeof(hd));
        if (hd.magic != kMagic || hd.version != kVersion) continue;
        const uint8_t* p = dg + sizeof(hd);
        int n = int(dg_len) - int(sizeof(hd));
        g_bytes += len;
        if (hd.type == kWelcome && n >= int(sizeof(Welcome))) {
          Welcome w;
          std::memcpy(&w, p, sizeof(w));
          if (w.width != g_width || w.height != g_height) {
            g_width = w.width;
            g_height = w.height;
            dec->Configure(w.width, w.height);
          }
        } else if (hd.type == kVideo && n > 4 && g_width) {
          uint32_t seq;
          std::memcpy(&seq, p, 4);
          re.OnChunk(seq, p + 4, size_t(n - 4));
        } else if (hd.type == kAudio && g_audio && n == int(4 + kAudioFrameSamples * 4)) {
          static uint32_t last_audio = 0;
          uint32_t seq;
          std::memcpy(&seq, p, 4);
          if (seq < last_audio && last_audio - seq < 1000) continue;  // late duplicate
          last_audio = seq;
          // Keep latency bounded: if we fell behind (> ~120 ms queued), drop it.
          if (SDL_GetAudioStreamQueued(g_audio) > int(kAudioRate * 4 * 120 / 1000)) {
            SDL_ClearAudioStream(g_audio);
          }
          SDL_PutAudioStreamData(g_audio, p + 4, n - 4);
          ++g_audio_frames;
        } else if (hd.type == kPong && n >= 8) {
          uint64_t t0;
          std::memcpy(&t0, p, 8);
          uint64_t now = uint64_t(Clock::now().time_since_epoch().count());
          g_rtt_ms = double(now - t0) * Clock::period::num * 1000.0 / Clock::period::den;
        }
      }
    }
    if (Clock::now() - last_tick > std::chrono::milliseconds(10)) {
      re.Tick();
      last_tick = Clock::now();
    }
  }
}

// ----------------------------------------------------------------- input --

StreamPad ReadPad(SDL_Gamepad* gp) {
  StreamPad pad{};
  auto axis = [&](SDL_GamepadAxis a) { return gp ? SDL_GetGamepadAxis(gp, a) : int16_t(0); };
  auto btn = [&](SDL_GamepadButton b) { return gp && SDL_GetGamepadButton(gp, b); };
  struct Map { SDL_GamepadButton b; uint16_t bit; };
  static const Map kMap[] = {
      {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
      {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},  {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
      {SDL_GAMEPAD_BUTTON_START, 0x0010},      {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
      {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},
      {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
      {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},      {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
      {SDL_GAMEPAD_BUTTON_WEST, 0x4000},       {SDL_GAMEPAD_BUTTON_NORTH, 0x8000},
  };
  for (const Map& m : kMap) {
    if (btn(m.b)) pad.buttons |= m.bit;
  }
  // SDL triggers are 0..32767; XInput 0..255. SDL Y axes grow downward.
  pad.left_trigger = uint8_t(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) >> 7);
  pad.right_trigger = uint8_t(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >> 7);
  auto flip = [](int16_t v) { return int16_t(v == -32768 ? 32767 : -v); };
  pad.thumb_lx = axis(SDL_GAMEPAD_AXIS_LEFTX);
  pad.thumb_ly = flip(axis(SDL_GAMEPAD_AXIS_LEFTY));
  pad.thumb_rx = axis(SDL_GAMEPAD_AXIS_RIGHTX);
  pad.thumb_ry = flip(axis(SDL_GAMEPAD_AXIS_RIGHTY));

  // Keyboard fallback, merged on top.
  const bool* k = SDL_GetKeyboardState(nullptr);
  auto stick = [&](SDL_Scancode neg, SDL_Scancode pos) {
    return int16_t((k[pos] ? 32767 : 0) - (k[neg] ? 32767 : 0));
  };
  if (int16_t v = stick(SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT)) pad.thumb_lx = v;
  if (int16_t v = stick(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP)) pad.thumb_ly = v;
  if (int16_t v = stick(SDL_SCANCODE_A, SDL_SCANCODE_D)) pad.thumb_rx = v;
  if (int16_t v = stick(SDL_SCANCODE_S, SDL_SCANCODE_W)) pad.thumb_ry = v;
  struct KMap { SDL_Scancode k; uint16_t bit; };
  static const KMap kKeys[] = {
      {SDL_SCANCODE_SPACE, 0x1000}, {SDL_SCANCODE_RETURN, 0x1000}, {SDL_SCANCODE_BACKSPACE, 0x2000},
      {SDL_SCANCODE_X, 0x4000},     {SDL_SCANCODE_Y, 0x8000},      {SDL_SCANCODE_Q, 0x0100},
      {SDL_SCANCODE_E, 0x0200},     {SDL_SCANCODE_TAB, 0x0020},    {SDL_SCANCODE_ESCAPE, 0x0010},
  };
  for (const KMap& m : kKeys) {
    if (k[m.k]) pad.buttons |= m.bit;
  }
  if (k[SDL_SCANCODE_Z]) pad.left_trigger = 255;
  if (k[SDL_SCANCODE_C]) pad.right_trigger = 255;
  return pad;
}

bool ParseArgs(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--host") o->host = next();
    else if (a == "--relay") o->relay = next();
    else if (a == "--match") o->match = next();
    else if (a == "--key") o->key = next();
    else if (a == "--port") o->port = uint16_t(std::stoi(next()));
    else if (a == "--name") o->name = next();
    else if (a == "--ffmpeg") { std::string f = next(); o->ffmpeg.assign(f.begin(), f.end()); }
  }
  if (o->ffmpeg.empty()) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    o->ffmpeg = (std::filesystem::path(exe).parent_path() / L"ffmpeg.exe").wstring();
  }
  return !o->host.empty() || (!o->relay.empty() && !o->match.empty() && !o->key.empty());
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  if (!ParseArgs(argc, argv, &opt)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NHL Legacy stream client",
                             "Usage: nhlstream --host <ip> [--port 47710] [--name <name>]\n"
                             "   or: nhlstream --relay <host:port> --match <hex> --key <hex>",
                             nullptr);
    return 1;
  }
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
  if (!opt.relay.empty()) {
    sockaddr_in relay{};
    if (!ResolveHostPort(opt.relay, 47800, &relay) ||
        !g_relay.Configure(relay, opt.match, opt.key, /*slot=*/1)) {
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NHL Legacy stream client",
                               ("Bad relay settings for " + opt.relay).c_str(), nullptr);
      return 1;
    }
    opt.host = opt.relay;  // for the title bar
  } else if (!ResolveHostPort(opt.host, opt.port, &g_host)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NHL Legacy stream client",
                             ("Cannot resolve host " + opt.host).c_str(), nullptr);
    return 1;
  }
  g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  int rcvbuf = 8 << 20;
  setsockopt(g_sock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
  u_long nb = 1;
  ioctlsocket(g_sock, FIONBIO, &nb);

  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
    std::string err = std::string("SDL_Init failed: ") + SDL_GetError();
    if (const char* d = std::getenv("NHLSTREAM_STATS")) {
      if (FILE* f = std::fopen((std::string(d) + "/stats.txt").c_str(), "a")) {
        std::fprintf(f, "%s\n", err.c_str());
        std::fclose(f);
      }
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "NHL Legacy stream client", err.c_str(), nullptr);
    return 1;
  }
  SDL_Window* win = SDL_CreateWindow("NHL Legacy - connecting...", 1280, 720, SDL_WINDOW_RESIZABLE);
  SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
  SDL_SetRenderVSync(ren, 1);
  SDL_AudioSpec spec{SDL_AUDIO_S16, 2, int(kAudioRate)};
  g_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
  if (g_audio) SDL_ResumeAudioStreamDevice(g_audio);
  SDL_Texture* tex = nullptr;
  uint32_t tex_w = 0, tex_h = 0;
  SDL_Gamepad* gp = nullptr;

  Decoder dec(opt.ffmpeg);
  std::thread net(NetThread, &dec);

  char hello[32] = {};
  std::strncpy(hello, opt.name.c_str(), sizeof(hello) - 1);
  uint32_t input_seq = 0;
  auto last_hello = Clock::time_point{}, last_ping = Clock::time_point{},
       last_input = Clock::time_point{}, last_title = Clock::now();
  uint64_t bytes_at_title = 0;
  // NHLSTREAM_STATS=<dir>: every 5 s write stats.txt and the latest frame as
  // frame.bmp there (lets tests verify the stream without a screenshot).
  const char* stats_dir = std::getenv("NHLSTREAM_STATS");
  auto last_stats = Clock::now();

  while (!g_quit) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT) g_quit = true;
      if (e.type == SDL_EVENT_GAMEPAD_ADDED && !gp) gp = SDL_OpenGamepad(e.gdevice.which);
      if (e.type == SDL_EVENT_GAMEPAD_REMOVED && gp &&
          SDL_GetGamepadID(gp) == e.gdevice.which) {
        SDL_CloseGamepad(gp);
        gp = nullptr;
      }
    }
    auto now = Clock::now();
    if (now - last_hello > std::chrono::seconds(1)) {  // join + keepalive
      Send(kHello, hello, sizeof(hello));
      last_hello = now;
    }
    if (now - last_ping > std::chrono::seconds(1)) {
      uint64_t t = uint64_t(now.time_since_epoch().count());
      Send(kPing, &t, 8);
      last_ping = now;
    }
    if (now - last_input > std::chrono::milliseconds(8)) {
      uint8_t p[4 + sizeof(StreamPad)];
      StreamPad pad = ReadPad(gp);
      ++input_seq;
      std::memcpy(p, &input_seq, 4);
      std::memcpy(p + 4, &pad, sizeof(pad));
      Send(kInput, p, sizeof(p));
      last_input = now;
    }
    if (now - last_title > std::chrono::seconds(1)) {
      double mbps = double(g_bytes - bytes_at_title) * 8 / 1e6;
      bytes_at_title = g_bytes;
      char title[160];
      std::snprintf(title, sizeof(title), "NHL Legacy - %s  |  ping %.0f ms  |  %.1f Mbps%s",
                    opt.host.c_str(), g_rtt_ms.load(), mbps, g_width ? "" : "  |  waiting for host");
      SDL_SetWindowTitle(win, title);
      last_title = now;
    }

    if (stats_dir && now - last_stats > std::chrono::seconds(5)) {
      last_stats = now;
      std::string dir = stats_dir;
      if (FILE* f = std::fopen((dir + "/stats.txt").c_str(), "a")) {
        std::fprintf(f, "frames=%llu audio_frames=%llu rtt_ms=%.1f size=%ux%u bytes=%llu\n",
                     (unsigned long long)g_frames_decoded.load(),
                     (unsigned long long)g_audio_frames.load(), g_rtt_ms.load(), g_width.load(),
                     g_height.load(), (unsigned long long)g_bytes.load());
        std::fclose(f);
      }
      std::lock_guard<std::mutex> lock(g_frame_mu);
      if (g_width && g_frame.size() == size_t(g_width) * g_height * 4) {
        SDL_Surface* s = SDL_CreateSurfaceFrom(g_width, g_height, SDL_PIXELFORMAT_RGBA32,
                                               g_frame.data(), int(g_width * 4));
        if (s) {
          SDL_SaveBMP(s, (dir + "/frame.bmp").c_str());
          SDL_DestroySurface(s);
        }
      }
    }

    {
      std::lock_guard<std::mutex> lock(g_frame_mu);
      if (g_frame_new && g_width) {
        if (!tex || tex_w != g_width || tex_h != g_height) {
          if (tex) SDL_DestroyTexture(tex);
          tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                  g_width, g_height);
          tex_w = g_width;
          tex_h = g_height;
        }
        if (g_frame.size() == size_t(tex_w) * tex_h * 4) {
          SDL_UpdateTexture(tex, nullptr, g_frame.data(), int(tex_w * 4));
        }
        g_frame_new = false;
      }
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    if (tex) {
      // Letterbox to the window, keeping the stream's aspect ratio.
      int ww, wh;
      SDL_GetWindowSizeInPixels(win, &ww, &wh);
      float scale = std::min(float(ww) / tex_w, float(wh) / tex_h);
      SDL_FRect dst{(ww - tex_w * scale) / 2, (wh - tex_h * scale) / 2, tex_w * scale,
                    tex_h * scale};
      SDL_RenderTexture(ren, tex, nullptr, &dst);
    }
    SDL_RenderPresent(ren);
  }

  Send(kBye, nullptr, 0);
  net.join();
  dec.Stop();
  if (gp) SDL_CloseGamepad(gp);
  SDL_Quit();
  return 0;
}
