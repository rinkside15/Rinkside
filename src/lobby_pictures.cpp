// Players' pictures beside their gamertags on the menus (src/lobby_pictures.h).

#include "src/lobby_pictures.h"

#include "generated/default/nhllegacy_init.h"
#include "src/account.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <rex/logging.h>
#include <string>
#include <thread>
#include <unordered_map>

REX_EXTERN(__imp__sub_825AF500);
REX_EXTERN(__imp__sub_825AF628);

namespace nhl::lobby_pictures {
namespace {
using Clock = std::chrono::steady_clock;
using Microsoft::WRL::ComPtr;

constexpr auto kPollEvery = std::chrono::seconds(10);
constexpr auto kShownFor = std::chrono::milliseconds(120);  // a label not drawn for this long is gone
constexpr size_t kMaxLayouts = 4096, kMaxPictures = 128;
constexpr float kSizeOfFont = 1.05f;  // picture diameter per font size
constexpr float kGapOfSize = 0.3f;    // space between picture and name, per diameter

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
  float left = 0, top = 0, bottom = 0, font = 0;
};

// A player label seen being drawn.
struct Seen {
  Label label;
  Clock::time_point at;
};

std::mutex g_mutex;
std::unordered_map<uint32_t, LayoutInfo> g_layouts;                      // layout object -> its field
std::unordered_map<std::string, std::string> g_players;                  // username -> picture url ("" none)
std::unordered_map<std::string, std::shared_ptr<const Picture>> g_pictures;  // url -> decoded
std::unordered_map<std::string, Seen> g_seen;                            // name + place -> last draw
std::atomic<bool> g_have_players{false};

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

// The player a label shows: exactly their name, or "name [...]" (team select's rating).
const std::string* PlayerOf(const std::string& text) {
  if (auto it = g_players.find(text); it != g_players.end()) return &it->first;
  if (const size_t cut = text.find(" ["); cut != std::string::npos && cut >= 3)
    if (auto it = g_players.find(text.substr(0, cut)); it != g_players.end()) return &it->first;
  return nullptr;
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
  HINTERNET session = WinHttpOpen(L"Rinkside-Pictures/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) return out;
  WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
  HINTERNET connection = WinHttpConnect(session, L"cdn.discordapp.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", wpath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                 : nullptr;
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
  WinHttpCloseHandle(session);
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

// Who is a player, from NHL_LOBBY_PICTURES_TEST ("label[=url],...").
std::vector<std::pair<std::string, std::string>> TestPlayers() {
  std::vector<std::pair<std::string, std::string>> out;
  const char* v = std::getenv("NHL_LOBBY_PICTURES_TEST");
  if (!v) return out;
  std::string list = v;
  for (size_t at = 0; at < list.size();) {
    size_t comma = list.find(',', at);
    if (comma == std::string::npos) comma = list.size();
    const std::string item = list.substr(at, comma - at);
    at = comma + 1;
    const size_t eq = item.find('=');
    if (!item.empty()) out.emplace_back(item.substr(0, eq), eq == std::string::npos ? "" : item.substr(eq + 1));
  }
  return out;
}

// The worker: who is online (and their picture addresses), and their pictures.
void Worker() {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const auto test = TestPlayers();
  std::unordered_map<std::string, int> failed;  // url -> tries
  for (;;) {
    std::optional<std::vector<std::pair<std::string, std::string>>> players;
    if (!test.empty()) players = test;
    else if (account::Available()) players = account::FetchOnlinePictures();
    if (players) {
      std::unordered_map<std::string, std::string> next(players->begin(), players->end());
      for (const auto& [name, url] : next) {
        if (url.empty() || failed[url] >= 3) continue;
        {
          std::lock_guard lock(g_mutex);
          if (g_pictures.count(url)) continue;
        }
        auto picture = std::make_shared<Picture>();
        picture->url = url;
        picture->rgba = Decode(Download(url));
        if (picture->rgba.empty()) {
          ++failed[url];
          continue;
        }
        std::lock_guard lock(g_mutex);
        if (g_pictures.size() >= kMaxPictures) g_pictures.clear();
        g_pictures[url] = std::move(picture);
      }
      std::lock_guard lock(g_mutex);
      g_players = std::move(next);
      g_have_players = !g_players.empty();
    }
    std::this_thread::sleep_for(kPollEvery);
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

std::vector<Label> Current() {
  std::vector<Label> out;
  const auto now = Clock::now();
  std::lock_guard lock(g_mutex);
  for (auto it = g_seen.begin(); it != g_seen.end();) {
    if (now - it->second.at > kShownFor) {
      it = g_seen.erase(it);
      continue;
    }
    // A label and its drop shadow, a pixel apart: one picture.
    const Label& l = it->second.label;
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
  if (!Enabled()) return;
  StartWorker();
  const uint32_t layout = ctx.r3.u32;
  if (!layout) return;
  LayoutInfo info;
  info.text = FieldText(base, field);
  info.left = Float(base, field + 4);
  info.top = Float(base, field + 8);
  info.bottom = Float(base, field + 16);
  info.font = Float(base, field + 56);
  std::lock_guard lock(g_mutex);
  if (g_layouts.size() >= kMaxLayouts) g_layouts.clear();
  g_layouts[layout] = std::move(info);
}

// Drawing a layout: r3 = layout, r4 = draw state (a 4x4 screen transform first:
// x scale at +0, y scale at +20, translation at +48/+52). A player's label is drawn
// moved right to make room for their picture.
extern "C" REX_FUNC(sub_825AF628) {
  if (!Enabled() || !g_have_players.load(std::memory_order_relaxed) || !ctx.r3.u32 || !ctx.r4.u32) {
    __imp__sub_825AF628(ctx, base);
    return;
  }
  const uint32_t state = ctx.r4.u32;
  float shift = 0;
  {
    std::lock_guard lock(g_mutex);
    const auto layout = g_layouts.find(ctx.r3.u32);
    const std::string* name = layout != g_layouts.end() ? PlayerOf(layout->second.text) : nullptr;
    const LayoutInfo* info = name ? &layout->second : nullptr;
    const float sx = Float(base, state + 0), sy = Float(base, state + 20);
    const float tx = Float(base, state + 48), ty = Float(base, state + 52);
    if (info && info->font > 1 && info->font < 200 && sx > 0.05f && sy > 0.05f && std::isfinite(tx) &&
        std::isfinite(ty)) {
      Label label;
      label.name = *name;
      label.size = info->font * kSizeOfFont * sy;
      label.x = tx + info->left * sx;
      const float box = info->bottom - info->top;
      label.y = ty + (box > 0 && box < info->font * 2 ? (info->top + info->bottom) / 2
                                                       : info->top + info->font * 0.6f) * sy;
      const std::string& url = g_players[*name];
      if (auto pic = g_pictures.find(url); !url.empty() && pic != g_pictures.end()) label.picture = pic->second;
      shift = label.size * (1 + kGapOfSize);
      const std::string key = *name + "@" + std::to_string(int(label.x)) + "," + std::to_string(int(label.y));
      g_seen[key] = Seen{std::move(label), Clock::now()};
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
