// VP6 host-decode bridge (env NHL_VP6_BRIDGE=1).
//
// The recompiled VP6 decoder has an unfixed arithmetic bug in its VMX128
// float IDCT (documentation/archive/vp6-fork-investigation.md): high-AC blocks decode with
// columns crushed to zero (green/black striping). Rather than patch the
// generated math, this bridge replaces the DECODED PIXELS at the movie
// player's publish seam with frames decoded on the host by ffmpeg:
//
//   input : the SDK's NtCreateFile exports the last opened *.vp6 guest path
//           in the NHL_VP6_LAST_OPEN process env var; the movie-setup hook
//           (sub_8277ABB8) maps it to a host file under --game_data_root.
//   decode: ffmpeg.exe (PATH or NHL_VP6_FFMPEG) is spawned per movie with
//           "-f rawvideo -pix_fmt yuv420p pipe:1"; a reader thread buffers
//           the raw frames (bounded).
//   output: the plane-publish hook (sub_8277CC98, see shared/media/vp6_hooks.cpp) calls
//           Vp6BridgePublish once per published frame; we overwrite the ring
//           slot's Y/U/V planes with the next ffmpeg frame. Rows are written
//           bottom-up (the ring renders vertically flipped - verified with a
//           gradient test pattern). On stream EOF the process is respawned
//           from frame 0 so looping menu movies keep playing (only if that
//           run delivered a frame; otherwise the movie is given up).
//
// Audio is untouched (the guest EA-audio path has always been correct); sync
// is inherently guest-paced because we only swap pixels at publish time.

#include "shared/media/vp6_bridge.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {

bool BridgeOn() {
  // Default ON: the recompiled decoder's IDCT bug corrupts every bright
  // movie frame, and the bridge degrades gracefully (guest frames) when
  // ffmpeg or the loose movie files are absent. NHL_VP6_BRIDGE=0 opts out.
  static const bool on = [] {
    const char* e = std::getenv("NHL_VP6_BRIDGE");
    return !e || !*e || *e != '0';
  }();
  return on;
}

void BridgeLog(const char* fmt, ...) {
  FILE* f = std::fopen("vp6_bridge.txt", "a");
  if (!f) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(f, fmt, ap);
  va_end(ap);
  std::fputc('\n', f);
  std::fclose(f);
}

// ---- movie decode state ------------------------------------------------------

struct BridgeState {
  std::mutex m;
  std::condition_variable cv;
  std::string host_path;   // current movie file on host
  HANDLE proc = nullptr;   // ffmpeg child
  HANDLE pipe_rd = nullptr;
  std::thread reader;
  // Frame-granular FIFO: whole decoded frames as moved vectors. NEVER buffer
  // the raw byte stream in a std::deque<uint8_t> - MSVC's deque uses 16-byte
  // blocks for byte elements, so bulk inserts/erases become millions of tiny
  // allocations and the publish (game) thread stalls for seconds per frame.
  std::deque<std::vector<uint8_t>> frames;
  std::vector<uint8_t> staging;         // partial-frame accumulation
  std::atomic<size_t> frame_size{0};    // w*h*3/2, set by the publish side
  std::atomic<bool> eof{false};
  std::atomic<bool> reader_stop{false};
  uint64_t frames_served = 0;
  // Guest frames published after the (re)start before ffmpeg delivered its
  // first frame. The guest's audio kept going through them, so that many
  // host frames are dropped once they arrive: host frame N on guest frame N.
  uint64_t behind = 0;
};

BridgeState& S() {
  static BridgeState s;
  return s;
}

constexpr size_t kMaxFrames = 24;             // decoded frames queued ahead
constexpr size_t kMaxStaging = 32ull << 20;   // pre-first-publish cap

void ReaderThread(HANDLE pipe_rd) {
  std::vector<uint8_t> chunk(1 << 20);
  for (;;) {
    if (S().reader_stop.load()) break;
    {
      // Backpressure: wait until the publish side drains the FIFO.
      std::unique_lock<std::mutex> lk(S().m);
      S().cv.wait_for(lk, std::chrono::milliseconds(100), [] {
        return S().reader_stop.load() || S().frames.size() < kMaxFrames ||
               (S().frame_size.load() == 0 &&
                S().staging.size() < kMaxStaging);
      });
      if (S().reader_stop.load()) break;
      if (S().frames.size() >= kMaxFrames) continue;
      if (S().frame_size.load() == 0 && S().staging.size() >= kMaxStaging)
        continue;
    }
    DWORD got = 0;
    if (!ReadFile(pipe_rd, chunk.data(), DWORD(chunk.size()), &got, nullptr) ||
        got == 0) {
      S().eof.store(true);
      std::lock_guard<std::mutex> lk(S().m);
      S().cv.notify_all();
      break;
    }
    std::lock_guard<std::mutex> lk(S().m);
    BridgeState& s = S();
    s.staging.insert(s.staging.end(), chunk.data(), chunk.data() + got);
    size_t fs = s.frame_size.load();
    if (fs) {
      size_t off = 0;
      while (s.staging.size() - off >= fs) {
        s.frames.emplace_back(s.staging.begin() + off,
                              s.staging.begin() + off + fs);
        off += fs;
      }
      if (off) s.staging.erase(s.staging.begin(), s.staging.begin() + off);
    }
    s.cv.notify_all();
  }
}

void StopMovie() {
  BridgeState& s = S();
  s.reader_stop.store(true);
  s.cv.notify_all();
  if (s.pipe_rd) CancelIoEx(s.pipe_rd, nullptr);
  if (s.reader.joinable()) s.reader.join();
  if (s.pipe_rd) CloseHandle(s.pipe_rd);
  if (s.proc) {
    TerminateProcess(s.proc, 0);
    CloseHandle(s.proc);
  }
  s.pipe_rd = nullptr;
  s.proc = nullptr;
  s.reader_stop.store(false);
  s.eof.store(false);
  std::lock_guard<std::mutex> lk(s.m);
  s.frames.clear();
  s.staging.clear();
  // The next movie may have other dimensions: stage its bytes until its first
  // publish says how big a frame is (the old size would cut its frames wrong).
  s.frame_size.store(0);
}

std::string FfmpegPath() {
  if (const char* e = std::getenv("NHL_VP6_FFMPEG"); e && *e) return e;
  return "ffmpeg.exe";  // PATH
}

bool StartMovie(const std::string& host_path) {
  BridgeState& s = S();
  StopMovie();
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 8 << 20)) return false;
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  std::string cmd = "\"" + FfmpegPath() +
                    "\" -v error -i \"" + host_path +
                    "\" -map 0:v:0 -f rawvideo -pix_fmt yuv420p pipe:1";
  // Hand ffmpeg only its stdout (and stderr if that is inheritable), never
  // the game's own inheritable sockets and files: a child holding a copy
  // keeps the game's endpoints open after the game closes them.
  HANDLE inherit[2] = {wr, nullptr};
  DWORD n_inherit = 1;
  HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
  DWORD err_flags = 0;
  if (err && err != INVALID_HANDLE_VALUE &&
      GetHandleInformation(err, &err_flags) &&
      (err_flags & HANDLE_FLAG_INHERIT)) {
    inherit[n_inherit++] = err;
  } else {
    err = nullptr;
  }
  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
  std::vector<uint8_t> attr_buf(attr_size);
  auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
  BOOL ok = InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size);
  const bool attrs_init = ok;
  if (ok) {
    ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherit, n_inherit * sizeof(HANDLE),
                                   nullptr, nullptr);
  }
  STARTUPINFOEXA si{};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdOutput = wr;
  si.StartupInfo.hStdError = err;
  si.lpAttributeList = attrs;
  PROCESS_INFORMATION pi{};
  std::vector<char> cmdbuf(cmd.begin(), cmd.end());
  cmdbuf.push_back(0);
  if (ok) {
    ok = CreateProcessA(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                        nullptr, nullptr, &si.StartupInfo, &pi);
  }
  const DWORD spawn_err = GetLastError();
  if (attrs_init) DeleteProcThreadAttributeList(attrs);
  CloseHandle(wr);
  if (!ok) {
    CloseHandle(rd);
    BridgeLog("spawn FAILED err=%lu cmd=%s", spawn_err, cmd.c_str());
    // Remember the path so the publish hook doesn't retry the spawn per
    // frame (e.g. ffmpeg not installed) - the guest's own frames show.
    s.host_path = host_path;
    return false;
  }
  CloseHandle(pi.hThread);
  s.proc = pi.hProcess;
  s.pipe_rd = rd;
  s.host_path = host_path;
  s.frames_served = 0;
  s.behind = 0;
  s.reader = std::thread(ReaderThread, rd);
  BridgeLog("spawned ffmpeg for %s", host_path.c_str());
  return true;
}

// Map a guest VFS path (game:\..., cache:\..., update:\...) to a host file
// under --game_data_root (parsed from the command line).
std::string GameDataRoot() {
  static const std::string root = [] {
    std::string cl = GetCommandLineA();
    const char* key = "--game_data_root";
    size_t p = cl.find(key);
    if (p == std::string::npos) return std::string();
    p += std::strlen(key);
    while (p < cl.size() && (cl[p] == ' ' || cl[p] == '=')) ++p;
    std::string v;
    if (p < cl.size() && cl[p] == '"') {
      size_t q = cl.find('"', p + 1);
      v = cl.substr(p + 1, q - p - 1);
    } else {
      size_t q = cl.find(' ', p);
      v = cl.substr(p, q - p);
    }
    return v;
  }();
  return root;
}

std::string MapGuestPath(std::string g) {
  for (auto& c : g)
    if (c == '/') c = '\\';
  auto strip = [&](const char* pfx) -> bool {
    size_t n = std::strlen(pfx);
    if (g.size() > n && _strnicmp(g.c_str(), pfx, n) == 0) {
      g = g.substr(n);
      return true;
    }
    return false;
  };
  std::string root = GameDataRoot();
  if (root.empty()) return {};
  if (strip("game:\\")) return root + "\\" + g;
  // cache:\X overlays game_data_root\_compiled\X (loose-asset tree).
  if (strip("cache:\\")) return root + "\\_compiled\\" + g;
  if (strip("update:\\")) return root + "\\" + g;
  // Raw device path - try as-is under the root.
  return root + "\\" + g;
}

}  // namespace

// Start (or switch) the decoder to whatever .vp6 the guest opened last. The
// file open happens asynchronously AFTER the movie-setup call, so this runs
// lazily from the publish hook too.
static void MaybeStartFromEnv(const char* who) {
  std::string host;
  char hostbuf[512] = {};
  DWORD hn = GetEnvironmentVariableA("NHL_VP6_LAST_OPEN_HOST", hostbuf,
                                     sizeof(hostbuf));
  if (hn && hn < sizeof(hostbuf)) {
    host = hostbuf;  // loose-tree open: already a host path
  } else {
    char guest[512] = {};
    DWORD n =
        GetEnvironmentVariableA("NHL_VP6_LAST_OPEN", guest, sizeof(guest));
    if (!n || n >= sizeof(guest)) return;
    host = MapGuestPath(guest);
  }
  // Already decoding it - or already tried and failed (don't respawn per
  // frame; StartMovie records the path on spawn failure).
  if (host == S().host_path) return;
  DWORD attrs = GetFileAttributesA(host.c_str());
  BridgeLog("%s: host='%s' exists=%d", who, host.c_str(),
            attrs != INVALID_FILE_ATTRIBUTES);
  if (attrs == INVALID_FILE_ATTRIBUTES) {
    // Remember it (no log line per frame) and stop feeding the previous
    // movie's frames into this one: the guest's own frames show.
    StopMovie();
    S().host_path = host;
    return;
  }
  StartMovie(host);
}

void Vp6BridgeOnMovieSetup() {
  if (!BridgeOn()) return;
  MaybeStartFromEnv("setup");
}

void Vp6BridgePublish(uint8_t* y, uint8_t* u, uint8_t* v, uint32_t w,
                      uint32_t h, uint32_t y_pitch, uint32_t c_pitch) {
  if (!BridgeOn()) return;
  MaybeStartFromEnv("publish");
  BridgeState& s = S();
  if (!s.proc) return;
  const size_t ysz = size_t(w) * h;
  const size_t csz = size_t(w / 2) * (h / 2);
  const size_t fsz = ysz + 2 * csz;
  std::vector<uint8_t> frame;
  {
    std::lock_guard<std::mutex> lk(s.m);
    if (s.frame_size.load() != fsz) {
      // First publish (or dimension change): teach the reader the frame size
      // and slice whatever it staged so far. Frames already queued were cut
      // at the old size; put their bytes back in stream order in front of the
      // staging bytes and cut them again. (Copying an old, smaller frame as
      // if it had the new size read past its end: crash reports 2026-11-17..20,
      // VCRUNTIME140 memcpy under the plane-publish hook at match start.)
      if (!s.frames.empty()) {
        std::vector<uint8_t> stream;
        size_t total = s.staging.size();
        for (const auto& f : s.frames) total += f.size();
        stream.reserve(total);
        for (const auto& f : s.frames) stream.insert(stream.end(), f.begin(), f.end());
        stream.insert(stream.end(), s.staging.begin(), s.staging.end());
        BridgeLog("frame size %zu -> %zu: re-cut %zu queued frames", s.frame_size.load(), fsz,
                  s.frames.size());
        s.frames.clear();
        s.staging = std::move(stream);
      }
      BridgeLog("frame size %ux%u (%zu bytes), %zu bytes staged", w, h, fsz, s.staging.size());
      s.frame_size.store(fsz);
      size_t off = 0;
      while (s.staging.size() - off >= fsz) {
        s.frames.emplace_back(s.staging.begin() + off,
                              s.staging.begin() + off + fsz);
        off += fsz;
      }
      if (off) s.staging.erase(s.staging.begin(), s.staging.begin() + off);
    }
    while (s.behind > 0 && !s.frames.empty()) {
      s.frames.pop_front();
      --s.behind;
    }
    if (!s.frames.empty()) {
      frame = std::move(s.frames.front());
      s.frames.pop_front();
    }
    s.cv.notify_all();
  }
  if (frame.empty()) {
    if (s.eof.load()) {
      std::string path = s.host_path;
      uint64_t served = s.frames_served;
      if (served == 0) {
        // This ffmpeg run ended without one frame shown (undecodable movie,
        // child killed): restarting it would only fail again, once per
        // frame. host_path stays set, so this movie is not retried.
        BridgeLog("eof after 0 frames - giving up on %s", path.c_str());
        StopMovie();
        return;
      }
      // Movie looped (menu attract) - restart the decode from frame 0.
      BridgeLog("eof after %llu frames - respawning %s",
                (unsigned long long)served, path.c_str());
      if (StartMovie(path)) s.behind = 1;  // this publish is the new frame 0
      return;
    }
    // Only the start-up gap is caught up: a later underrun keeps the old
    // behaviour, as dropping frames then would show more guest frames.
    if (s.frames_served == 0) ++s.behind;
    return;  // underrun: keep the guest's own frame this once
  }
  // The reader can cut a frame with a size read just before this publish
  // changed it; never copy a frame that is not exactly this publish's size.
  if (frame.size() != fsz) return;
  // The ring renders vertically flipped relative to write order: write frame
  // row r into plane row (h-1-r).
  const uint8_t* fy = frame.data();
  const uint8_t* fu = frame.data() + ysz;
  const uint8_t* fv = frame.data() + ysz + csz;
  if (y) {
    for (uint32_t r = 0; r < h; ++r)
      std::memcpy(y + size_t(h - 1 - r) * y_pitch, fy + size_t(r) * w, w);
  }
  const uint32_t cw = w / 2, ch = h / 2;
  if (u) {
    for (uint32_t r = 0; r < ch; ++r)
      std::memcpy(u + size_t(ch - 1 - r) * c_pitch, fu + size_t(r) * cw, cw);
  }
  if (v) {
    for (uint32_t r = 0; r < ch; ++r)
      std::memcpy(v + size_t(ch - 1 - r) * c_pitch, fv + size_t(r) * cw, cw);
  }
  ++s.frames_served;
  if (s.frames_served % 120 == 0) {
    BridgeLog("served %llu frames tick=%lu queue=%zu",
              (unsigned long long)s.frames_served,
              (unsigned long)GetTickCount(), s.frames.size());
  }
}
