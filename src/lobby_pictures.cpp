// Players' pictures beside their gamertags on the menus (src/lobby_pictures.h).

#include "src/lobby_pictures.h"

#include "generated/default/nhllegacy_init.h"
#include "src/account.h"
#include "src/frame_pacing.h"
#include "src/live_score.h"
#include "src/scorer_banner.h"
#include "src/voice.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>

#include "src/http_session.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <rex/logging.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

REX_EXTERN(__imp__sub_825AF500);
REX_EXTERN(__imp__sub_825AF628);
REX_EXTERN(__imp__sub_825AC9D0);

namespace nhl::lobby_pictures {
namespace {
using Clock = std::chrono::steady_clock;
using Microsoft::WRL::ComPtr;

constexpr auto kPollEvery = std::chrono::seconds(10);
constexpr auto kShownFor = std::chrono::milliseconds(120);  // a label not drawn for this long is gone
constexpr size_t kMaxLayouts = 4096, kMaxPictures = 128;
constexpr auto kSeenFor = std::chrono::minutes(30);  // a name from the Blaze server counts this long
constexpr float kSizeOfFont = 0.8f;   // picture diameter per font size (inside a list row's bar)
constexpr float kGapOfSize = 0.3f;    // space between picture and name, per diameter
constexpr float kMiddleOfFont = 0.57f;  // the letters' middle below the line's top, per font size
constexpr float kBadgeOfSize = 0.8f;    // the verified badge's diameter per picture diameter

bool Enabled() {
  static const bool on = [] {
    const char* v = std::getenv("NHL_LOBBY_PICTURES");
    return !(v && std::strcmp(v, "0") == 0);
  }();
  return on;
}

// What the menus' text field layouts say (sub_825AF500's field description).
struct LayoutInfo {
  std::string text;
  float left = 0, top = 0, right = 0, bottom = 0, font = 0;
  uint32_t field_flags = 0;  // +20
  uint32_t field = 0;        // for the dev log
};

// A player label seen being drawn.
struct Seen {
  Label label;
  Clock::time_point at;
  uint64_t frame = 0, seq = 0;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // picture and name together
};

// A label drawn (any text), for what covers a name: its frame, order and text area.
struct Drawn {
  uint64_t frame = 0, seq = 0;
  std::string name;  // the player it shows, if any
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

std::mutex g_mutex;
std::unordered_map<uint32_t, LayoutInfo> g_layouts;                      // layout object -> its field
std::unordered_map<std::string, std::string> g_players;                  // username -> picture url ("" none)
std::unordered_set<std::string> g_verified;                              // usernames with the verified badge
struct Cached {
  std::shared_ptr<const Picture> picture;
  Clock::time_point used;  // last asked for or drawn: the least recently used goes when full
};
std::unordered_map<std::string, Cached> g_pictures;                      // url -> decoded
std::unordered_map<std::string, int> g_failed;                           // url -> failed downloads
std::unordered_map<std::string, Seen> g_seen;                            // name + place -> last draw
std::atomic<bool> g_have_players{false};
std::condition_variable g_wake;    // PictureFor asked for one
std::vector<std::string> g_asked;  // under g_mutex
// Names received from the Blaze server, and when last; the online names to look for.
std::mutex g_net_mutex;
std::unordered_map<std::string, Clock::time_point> g_heard;
std::vector<std::string> g_listen;  // under g_net_mutex
std::string g_carry;                // the end of the last receive (a name split across two)
bool g_test = false;                // NHL_LOBBY_PICTURES_TEST: no Blaze server needed
std::atomic<uint64_t> g_frame{0};
uint64_t g_seq = 0;
std::array<Drawn, 2048> g_drawn;  // the latest draws, a ring
size_t g_drawn_next = 0;

float Float(uint8_t* base, uint32_t at) {
  const uint32_t bits = REX_LOAD_U32(at);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

// The 8-bit text a field description points at (+68), printable ASCII only.
std::string FieldText(uint8_t* base, uint32_t field) {
  const uint32_t p = REX_LOAD_U32(field + 68);
  std::string out;
  if (p < 0x40000000u) return out;
  for (int i = 0; i < 64; ++i) {
    const char c = char(REX_LOAD_U8(p + i));
    if (!c) return out;
    if (c < 0x20 || c > 0x7E) return {};
    out += c;
  }
  return {};  // longer than any name
}

// Whether this game received the name from the Blaze server lately.
bool Heard(const std::string& name) {
  if (g_test) return true;
  std::lock_guard lock(g_net_mutex);
  const auto it = g_heard.find(name);
  return it != g_heard.end() && Clock::now() - it->second < kSeenFor;
}

// The player a label shows: exactly their name, or "name [...]" (team select's rating).
const std::string* PlayerOf(const std::string& text) {
  const std::string* name = nullptr;
  if (auto it = g_players.find(text); it != g_players.end()) {
    name = &it->first;
  } else if (const size_t cut = text.find(" ["); cut != std::string::npos && cut >= 3) {
    if (auto it = g_players.find(text.substr(0, cut)); it != g_players.end()) name = &it->first;
  }
  return name && Heard(*name) ? name : nullptr;
}

// In a match (playing, its voice/Match session, or the scoreboard up): no verified
// badge then, on the pause menus either; it's for the menus.
bool InMatch() {
  return nhl::frame_pacing::InGameplay() || nhl::voice::GetStatus().in_match ||
         nhl::live_score::Shown().has_value();
}

// --- pictures --------------------------------------------------------------------------

// GET https://cdn.discordapp.com/<path>: the bytes (at most 2 MB), or empty.
std::vector<uint8_t> Download(const std::string& url) {
  constexpr const char* kHost = "https://cdn.discordapp.com/";
  std::vector<uint8_t> out;
  if (url.rfind(kHost, 0) != 0) return out;
  std::string path = url.substr(std::strlen(kHost) - 1);
  if (const size_t q = path.find('?'); q != std::string::npos) path.resize(q);
  path += "?size=64";
  const std::wstring wpath(path.begin(), path.end());
  const HINTERNET session = HttpSession();
  if (!session) return out;
  HINTERNET connection = WinHttpConnect(session, L"cdn.discordapp.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", wpath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                 : nullptr;
  if (request) WinHttpSetTimeouts(request, 5000, 5000, 5000, 5000);
  DWORD status = 0, size = sizeof(status);
  if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
      WinHttpReceiveResponse(request, nullptr) &&
      WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                          &status, &size, WINHTTP_NO_HEADER_INDEX) &&
      status == 200) {
    for (;;) {
      uint8_t bytes[8192];
      DWORD read = 0;
      if (!WinHttpReadData(request, bytes, sizeof(bytes), &read) || !read) break;
      if (out.size() + read > 2 * 1024 * 1024) {
        out.clear();
        break;
      }
      out.insert(out.end(), bytes, bytes + read);
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connection) WinHttpCloseHandle(connection);
  return out;
}

// An image file to kPicturePixels square straight RGBA (Windows Imaging); empty if it won't decode.
std::vector<uint8_t> Decode(const std::vector<uint8_t>& file) {
  std::vector<uint8_t> rgba;
  ComPtr<IWICImagingFactory> wic;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICFormatConverter> rgba_converter;
  if (file.empty() ||
      FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
      FAILED(wic->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(file.data()), DWORD(file.size()))) ||
      FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(frame.Get(), kPicturePixels, kPicturePixels, WICBitmapInterpolationModeHighQualityCubic)) ||
      FAILED(wic->CreateFormatConverter(&rgba_converter)) ||
      FAILED(rgba_converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                        0.0, WICBitmapPaletteTypeCustom)))
    return rgba;
  rgba.resize(size_t(kPicturePixels) * kPicturePixels * 4);
  if (FAILED(rgba_converter->CopyPixels(nullptr, kPicturePixels * 4, UINT(rgba.size()), rgba.data()))) rgba.clear();
  return rgba;
}

// Who is a player, from NHL_LOBBY_PICTURES_TEST ("[*]label[=url],...", * = verified).
std::vector<account::OnlinePicture> TestPlayers() {
  std::vector<account::OnlinePicture> out;
  const char* v = std::getenv("NHL_LOBBY_PICTURES_TEST");
  if (!v) return out;
  std::string list = v;
  for (size_t at = 0; at < list.size();) {
    size_t comma = list.find(',', at);
    if (comma == std::string::npos) comma = list.size();
    std::string item = list.substr(at, comma - at);
    at = comma + 1;
    const bool verified = !item.empty() && item[0] == '*';
    if (verified) item.erase(0, 1);
    const size_t eq = item.find('=');
    if (!item.empty())
      out.push_back({item.substr(0, eq), eq == std::string::npos ? "" : item.substr(eq + 1), verified});
  }
  return out;
}

// Whether a picture should be downloaded: not cached, not given up on (three failures).
bool Wanted(const std::string& url) {  // under g_mutex
  if (url.empty() || g_pictures.count(url)) return false;
  const auto it = g_failed.find(url);
  return it == g_failed.end() || it->second < 3;
}

// Queues a picture for the worker unless cached, given up on or already queued.
void Ask(const std::string& url) {  // under g_mutex
  if (Wanted(url) && std::find(g_asked.begin(), g_asked.end(), url) == g_asked.end()) {
    g_asked.push_back(url);
    g_wake.notify_one();
  }
}

// Downloads and decodes a picture into the cache, making room by dropping the least
// recently used one; a picture that won't load counts a failure.
void Fetch(const std::string& url) {
  auto picture = std::make_shared<Picture>();
  picture->url = url;
  picture->rgba = Decode(Download(url));
  std::lock_guard lock(g_mutex);
  if (picture->rgba.empty()) {
    ++g_failed[url];
    return;
  }
  if (g_pictures.size() >= kMaxPictures)
    g_pictures.erase(std::min_element(g_pictures.begin(), g_pictures.end(), [](const auto& a, const auto& b) {
      return a.second.used < b.second.used;
    }));
  g_pictures[url] = {std::move(picture), Clock::now()};
}

// The worker: who is online (and their picture addresses), their pictures, and
// pictures asked for by address (PictureFor, a drawn label).
void Worker() {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const auto test = TestPlayers();
  g_test = !test.empty();
  auto wanted = [](const std::string& url) {
    std::lock_guard lock(g_mutex);
    return Wanted(url);
  };
  // Online players' pictures are fetched ahead only while the cache has room; past
  // that, only what is drawn (asked) is fetched, so a full cache never churns.
  auto room = [] {
    std::lock_guard lock(g_mutex);
    return g_pictures.size() < kMaxPictures;
  };
  auto next_poll = Clock::now();
  for (;;) {
    if (Clock::now() >= next_poll) {
      next_poll = Clock::now() + kPollEvery;
      std::optional<std::vector<account::OnlinePicture>> players;
      if (!test.empty()) players = test;
      else if (account::Available()) players = account::FetchOnlinePictures();
      if (players) {
        std::unordered_map<std::string, std::string> next;
        std::unordered_set<std::string> verified;
        for (const auto& p : *players) {
          next.emplace(p.name, p.avatar);
          if (p.verified) verified.insert(p.name);
        }
        std::vector<std::string> urls;
        for (const auto& [name, url] : next) urls.push_back(url);
        {
          std::lock_guard net(g_net_mutex);
          g_listen.clear();
          for (const auto& [name, url] : next) g_listen.push_back(name);
        }
        {
          // Published before the downloads, so names and initials show while they run.
          std::lock_guard lock(g_mutex);
          g_players = std::move(next);
          g_verified = std::move(verified);
          g_have_players = !g_players.empty();
        }
        for (const std::string& url : urls)
          if (wanted(url)) {
            if (!room()) break;
            Fetch(url);
          }
      }
    }
    std::vector<std::string> asked;
    {
      std::unique_lock lock(g_mutex);
      g_wake.wait_until(lock, next_poll, [] { return !g_asked.empty(); });
      asked.swap(g_asked);
    }
    for (const std::string& url : asked)
      if (wanted(url)) Fetch(url);
  }
  if (SUCCEEDED(com)) CoUninitialize();
}

void StartWorker() {
  static std::once_flag once;
  std::call_once(once, [] {
    REXLOG_INFO("[lobby-pictures] on");
    std::thread(Worker).detach();
  });
}

}  // namespace

void SawNetworkData(const uint8_t* data, size_t size) {
  if (!Enabled() || !data || !size) return;
  std::lock_guard lock(g_net_mutex);
  if (g_listen.empty()) return;
  std::string bytes = g_carry;
  bytes.append(reinterpret_cast<const char*>(data), size);
  const auto now = Clock::now();
  for (const std::string& name : g_listen) {
    const std::string wanted = name + std::string(1, '\0');
    for (size_t at = bytes.find(wanted); at != std::string::npos; at = bytes.find(wanted, at + 1)) {
      // A whole string, not the end of a longer name.
      const unsigned char before = at ? static_cast<unsigned char>(bytes[at - 1]) : 0;
      if (std::isalnum(before) || before == '_') continue;
      g_heard[name] = now;
      break;
    }
  }
  constexpr size_t kKeep = 20;  // longer than any name and its zero
  g_carry = bytes.size() > kKeep ? bytes.substr(bytes.size() - kKeep) : bytes;
}

std::shared_ptr<const Picture> PictureFor(const std::string& url) {
  if (url.empty()) return nullptr;
  StartWorker();
  std::lock_guard lock(g_mutex);
  if (auto it = g_pictures.find(url); it != g_pictures.end()) {
    it->second.used = Clock::now();
    return it->second.picture;
  }
  Ask(url);
  return nullptr;
}

std::shared_ptr<const Picture> PictureForName(const std::string& name) {
  if (name.empty() || !Enabled()) return nullptr;
  StartWorker();
  std::string url;
  {
    std::lock_guard lock(g_mutex);
    if (auto it = g_players.find(name); it != g_players.end()) url = it->second;
  }
  return PictureFor(url);
}

std::vector<Label> Current() {
  std::vector<Label> out;
  const auto now = Clock::now();
  std::lock_guard lock(g_mutex);
  for (auto it = g_seen.begin(); it != g_seen.end();) {
    if (now - it->second.at > kShownFor) {
      it = g_seen.erase(it);
      continue;
    }
    // Covered: a later label of the same frame (a panel's own text) over an eighth of it.
    const Seen& seen = it->second;
    const float area = std::max(1.0f, (seen.x1 - seen.x0) * (seen.y1 - seen.y0));
    float most = 0;
    int same_frame = 0;
    // Newest first: the ring is in draw order, so the draws after this label end at its seq.
    for (size_t k = 1; k <= g_drawn.size(); ++k) {
      const Drawn& d = g_drawn[(g_drawn_next + g_drawn.size() - k) % g_drawn.size()];
      if (d.seq <= seen.seq) break;
      if (d.frame != seen.frame || d.name == seen.label.name) continue;
      ++same_frame;
      const float w = std::min(d.x1, seen.x1) - std::max(d.x0, seen.x0);
      const float h = std::min(d.y1, seen.y1) - std::max(d.y0, seen.y0);
      if (w > 0 && h > 0) most = std::max(most, w * h / area);
    }
    const bool covered = most > 0.125f;
    static const bool log = std::getenv("NHL_LOBBY_PICTURES_LOG") != nullptr;
    static auto next_log = Clock::now();
    if (log && now >= next_log) {
      next_log = now + std::chrono::seconds(2);
      REXLOG_INFO("[lobby-pictures] {} at {},{}: frame {} later-in-frame {} most {:.2f} covered {}", seen.label.name,
                  seen.x0, seen.y0, seen.frame, same_frame, most, covered);
    }
    if (covered) {
      ++it;
      continue;
    }
    // A label and its drop shadow, a pixel apart: one picture.
    const Label& l = seen.label;
    const bool twin = std::any_of(out.begin(), out.end(), [&](const Label& o) {
      return o.name == l.name && std::fabs(o.x - l.x) < 3 && std::fabs(o.y - l.y) < 3;
    });
    if (!twin) out.push_back(l);
    ++it;
  }
  return out;
}

}  // namespace nhl::lobby_pictures

using namespace nhl::lobby_pictures;

// A text field's layout: r3 = the field's description (+68 text, +4..+16 box
// left/top/right/bottom, +56 font size); returns the layout object.
extern "C" REX_FUNC(sub_825AF500) {
  const uint32_t field = ctx.r3.u32;
  __imp__sub_825AF500(ctx, base);
  // The EASHL scorer banner reads the goal overlay's text (src/scorer_banner.h).
  if (field) nhl::scorer_banner::OnTextLaid(FieldText(base, field), Float(base, field + 56));
  {  // NHL_HUD_TEXT_LOG=1: every new text a field is laid out with, once (finding UI text)
    static const bool log_text = std::getenv("NHL_HUD_TEXT_LOG") != nullptr;
    static std::mutex log_mutex;
    static std::unordered_set<std::string> logged;
    if (log_text && field) {
      std::string t;
      if (const uint32_t p = REX_LOAD_U32(field + 68); p >= 0x40000000u)
        for (int i = 0; i < 200; ++i) {
          const char c = char(REX_LOAD_U8(p + i));
          if (!c) break;
          t += (c < 0x20 || c > 0x7E) ? '?' : c;
        }
      std::lock_guard lock(log_mutex);
      if (!t.empty() && logged.size() < 20000 && logged.insert(t).second)
        REXLOG_INFO("[hud-text] '{}' box {:.1f},{:.1f}-{:.1f},{:.1f} font {:.1f}", t, Float(base, field + 4),
                    Float(base, field + 8), Float(base, field + 12), Float(base, field + 16), Float(base, field + 56));
    }
  }
  // The layouts are kept for the live score (the in-game scoreboard) too.
  if (!Enabled() && !nhl::live_score::Wanted()) return;
  if (Enabled()) StartWorker();
  const uint32_t layout = ctx.r3.u32;
  if (!layout) return;
  LayoutInfo info;
  info.text = FieldText(base, field);
  info.left = Float(base, field + 4);
  info.top = Float(base, field + 8);
  info.right = Float(base, field + 12);
  info.bottom = Float(base, field + 16);
  info.field_flags = REX_LOAD_U32(field + 20);
  info.font = Float(base, field + 56);
  std::lock_guard lock(g_mutex);
  if (g_layouts.size() >= kMaxLayouts) g_layouts.clear();
  g_layouts[layout] = std::move(info);
}

// The menus drawing a frame: draws are grouped by frame to tell what covers a name.
extern "C" REX_FUNC(sub_825AC9D0) {
  g_frame.fetch_add(1, std::memory_order_relaxed);
  __imp__sub_825AC9D0(ctx, base);
}

// Drawing a layout: r3 = layout, r4 = draw state (a 4x4 screen transform first:
// x scale at +0, y scale at +20, translation at +48/+52; then the colour
// transform's multipliers in percent, alpha at +68). A player's label is drawn
// moved to make room for their picture: right of a left-aligned picture, left of
// a right-aligned one.
extern "C" REX_FUNC(sub_825AF628) {
  // The in-game scoreboard's boxes, where they're drawn, for the live score.
  if (ctx.r3.u32 && ctx.r4.u32 && nhl::live_score::Wanted()) {
    std::string text;
    float x = 0, y = 0;
    {
      std::lock_guard lock(g_mutex);
      const auto layout = g_layouts.find(ctx.r3.u32);
      // The scoreboard's boxes are 70.5 wide (the box runs -2..70.5).
      if (layout != g_layouts.end() && std::fabs(layout->second.right - 70.5f) < 0.75f) {
        const uint32_t state = ctx.r4.u32;
        const float sx = Float(base, state + 0), sy = Float(base, state + 20);
        if (Float(base, state + 68) > 5 && sx > 0.05f && sy > 0.05f) {
          text = layout->second.text;
          x = Float(base, state + 48) + layout->second.left * sx;
          y = Float(base, state + 52) + layout->second.top * sy;
        }
      }
    }
    if (!text.empty()) nhl::live_score::OnBoxDrawn(text, x, y);
  }
  if (!Enabled() || !g_have_players.load(std::memory_order_relaxed) || !ctx.r3.u32 || !ctx.r4.u32) {
    __imp__sub_825AF628(ctx, base);
    return;
  }
  const uint32_t state = ctx.r4.u32;
  float shift = 0;
  {
    std::lock_guard lock(g_mutex);
    const auto layout = g_layouts.find(ctx.r3.u32);
    if (layout == g_layouts.end()) {
      __imp__sub_825AF628(ctx, base);
      return;
    }
    const LayoutInfo& info = layout->second;
    const float sx = Float(base, state + 0), sy = Float(base, state + 20);
    const float tx = Float(base, state + 48), ty = Float(base, state + 52);
    const float alpha = std::clamp(Float(base, state + 68) / 100.0f, 0.0f, 1.0f);
    const bool sane = info.font > 1 && info.font < 200 && sx > 0.05f && sy > 0.05f && std::isfinite(tx) &&
                      std::isfinite(ty) && std::isfinite(alpha);
    const std::string* name = sane ? PlayerOf(info.text) : nullptr;
    // Where the text itself is (the box can be much wider): its width is estimated
    // from the font, as the layout doesn't keep it.
    const int align = int(info.field_flags & 3);  // 0 left, 1 right, 2 centre
    const float box_l = tx + info.left * sx, box_r = tx + info.right * sx;
    const float est = std::min(box_r - box_l, float(info.text.size()) * info.font * 0.55f * sx);
    float text_l = align == 1 ? box_r - est : align == 2 ? (box_l + box_r - est) / 2 : box_l;
    // The letters: from the line's top (the box's top plus its 2-unit gutter) down
    // about a font size; their middle is where a picture centres.
    const float y0 = ty + (info.top + 2) * sy, y1 = y0 + info.font * sy;
    Drawn drawn;
    drawn.frame = g_frame.load(std::memory_order_relaxed);
    drawn.seq = ++g_seq;
    drawn.name = name ? *name : std::string();
    if (name && alpha > 0.05f && box_r > 0 && box_l < 1280 && y1 > 0 && y0 < 720) {
      Label label;
      label.name = *name;
      label.alpha = alpha;
      label.size = info.font * kSizeOfFont * sy;
      // A verified player's badge sits between the picture and the name (exact there,
      // where the end of the name is only estimated): [picture] [badge] name, or
      // name [badge] [picture] when right-aligned.
      label.verified = g_verified.count(*name) && !InMatch();
      if (label.verified) {
        label.badge_size = label.size * kBadgeOfSize;
        static const bool log = std::getenv("NHL_LOBBY_PICTURES_LOG") != nullptr;
        static std::unordered_set<std::string> logged;  // under g_mutex
        if (log && logged.insert(*name).second)
          REXLOG_INFO("[lobby-pictures] verified badge: {} (align {})", *name, align);
      }
      const float picture_step = label.size * (1 + kGapOfSize);
      const float badge_step = label.verified ? label.badge_size * (1 + kGapOfSize) : 0.0f;
      shift = picture_step + badge_step;
      if (align == 1) {  // picture after the name, which moves left
        shift = -shift;
        label.x = box_r - label.size;
        label.badge_x = box_r - picture_step - label.badge_size;
      } else if (align == 2) {  // the name moves right by half, picture before it
        shift /= 2;
        label.x = text_l - std::fabs(shift);
        label.badge_x = label.x + picture_step;
      } else {
        label.x = text_l;
        label.badge_x = label.x + picture_step;
      }
      text_l += shift;
      label.y = y0 + info.font * kMiddleOfFont * sy;
      const std::string& url = g_players[*name];
      if (auto pic = g_pictures.find(url); !url.empty() && pic != g_pictures.end()) {
        pic->second.used = Clock::now();
        label.picture = pic->second.picture;
      } else {
        Ask(url);
      }
      const std::string key = *name + "@" + std::to_string(int(label.x)) + "," + std::to_string(int(label.y));
      Seen& seen = g_seen[key];
      seen.label = std::move(label);
      seen.at = Clock::now();
      seen.frame = drawn.frame;
      seen.seq = drawn.seq;
      seen.x0 = std::min(seen.label.x, text_l);
      seen.x1 = std::max(seen.label.x + seen.label.size, text_l + est);
      seen.y0 = y0;
      seen.y1 = y1;
    }
    // Every visible label, for telling which names something drawn later covers.
    if (alpha > 0.05f && sane) {
      drawn.x0 = text_l;
      drawn.x1 = text_l + est;
      drawn.y0 = y0;
      drawn.y1 = y1;
      g_drawn[g_drawn_next] = std::move(drawn);
      g_drawn_next = (g_drawn_next + 1) % g_drawn.size();
    }
  }
  if (shift == 0) {
    __imp__sub_825AF628(ctx, base);
    return;
  }
  const uint32_t at = state + 48, original = REX_LOAD_U32(at);
  float moved;
  std::memcpy(&moved, &original, 4);
  moved += shift;
  uint32_t bits;
  std::memcpy(&bits, &moved, 4);
  REX_STORE_U32(at, bits);
  __imp__sub_825AF628(ctx, base);
  REX_STORE_U32(at, original);
}
