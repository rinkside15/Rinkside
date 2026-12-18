// PlayStation button icons (see ps_buttons.h).
//
// The menus draw every button prompt from one set of icon movies, named the PlayStation way
// (fe/ion/external/cafe/artassets/icons: x, c, s, t, l1, r2, str, ...), which import the
// platform's pictures from fe/ion/external/ion_sports07/platform/proxy/art (a, b, x, y, lb, rt,
// start, select, hud, l3, las_*, ras_*, dpad_*, controllers). The Xbox 360 game only ships
// Xbox pictures there, so with a PlayStation controller each one is served redrawn as it is
// opened (shared/frontend/branding_assets.cpp PlayStationButton, RinkSide's own art from
// tools/content/ps_button_art.py).
//
// The controller is found the way Windows lists it: a HID game controller (Raw Input,
// usage page 1, gamepad or joystick) made by Sony (vendor 054C), wired or Bluetooth: DualShock 3
// (with its driver), DualShock 4, DualSense, DualSense Edge. (SDL, which the SDK's input
// driver uses, is linked into the runtime and not exported, so it cannot be asked.) A
// PlayStation-style pad from another maker counts as other. The answer is taken when an icon
// file is opened (kept for a second, as a screen opens many at once); the game keeps a screen's icons once loaded, so a controller plugged in
// later shows on the screens loaded after it.

#include "shared/input/ps_buttons.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/logging.h>

#include "shared/frontend/branding.h"

namespace nhl::ps_buttons {
namespace {

constexpr USHORT kSony = 0x054C;

// The Sony controller's name by product id, for the log.
const char *SonyModel(DWORD product) {
  switch (product) {
    case 0x0268: return "DualShock 3";
    case 0x05C4: case 0x09CC: case 0x0BA0: return "DualShock 4";
    case 0x0CE6: return "DualSense";
    case 0x0DF2: return "DualSense Edge";
    default: return "Sony controller";
  }
}

int Forced() {  // 1 PlayStation, 0 Xbox, -1 as the controller says
  static const int forced = [] {
    const char *v = std::getenv("NHL_BUTTON_ICONS");
    if (!v || !*v) return -1;
    std::string s(v);
    for (auto &c : s) c = char(std::tolower(uint8_t(c)));
    if (s == "playstation" || s == "ps") return 1;
    if (s == "xbox") return 0;
    return -1;
  }();
  return forced;
}

constexpr std::string_view kArt = "fe\\ion\\external\\ion_sports07\\platform\\proxy\\art\\";

bool StartsWithCi(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i)
    if (std::tolower(uint8_t(s[i])) != std::tolower(uint8_t(prefix[i]))) return false;
  return true;
}

}  // namespace

bool PlayStationPad() {
  if (const int f = Forced(); f >= 0) return f == 1;
  // A screen opens dozens of icon files at once: list the devices at most once a second.
  static std::atomic<ULONGLONG> checked_at{0};
  static std::atomic<bool> last{false};
  const ULONGLONG now = GetTickCount64();
  if (const ULONGLONG at = checked_at.load(); at && now - at < 1000) return last.load();
  UINT count = 0;
  if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0 || !count) count = 0;
  std::vector<RAWINPUTDEVICELIST> devices(count);
  if (count && GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1)) count = 0;
  bool ps = false;
  unsigned pads = 0;
  const char *which = "";
  for (UINT i = 0; i < count && !ps; ++i) {
    if (devices[i].dwType != RIM_TYPEHID) continue;
    RID_DEVICE_INFO info{};
    info.cbSize = sizeof(info);
    UINT size = sizeof(info);
    if (GetRawInputDeviceInfoW(devices[i].hDevice, RIDI_DEVICEINFO, &info, &size) == UINT(-1)) continue;
    const auto &hid = info.hid;
    if (hid.usUsagePage != 1 || (hid.usUsage != 4 && hid.usUsage != 5)) continue;  // joystick, gamepad
    ++pads;
    if (hid.dwVendorId == kSony) ps = true, which = SonyModel(hid.dwProductId);
  }
  static std::atomic<int> logged{-1};
  if (logged.exchange(ps) != int(ps)) {
    if (ps) REXLOG_INFO("[ps-buttons] {}: PlayStation button icons", which);
    else REXLOG_INFO("[ps-buttons] no PlayStation controller ({} HID game controller(s)): the game's own button icons", pads);
  }
  last.store(ps);
  checked_at.store(now);
  return ps;
}

std::shared_ptr<const std::vector<uint8_t>> Serve(std::string_view path, const std::filesystem::path &host) {
  if (!StartsWithCi(path, kArt) || path.size() <= kArt.size() + 4) return nullptr;
  std::string stem(path.substr(kArt.size()));
  for (auto &c : stem) c = char(std::tolower(uint8_t(c)));
  if (stem.size() < 5 || stem.compare(stem.size() - 4, 4, ".big") != 0 || stem.find('\\') != std::string::npos)
    return nullptr;
  stem.resize(stem.size() - 4);
  if (!PlayStationPad()) return nullptr;
  // Each icon is redrawn once and kept (a few KB each); one that stays is remembered as such.
  static std::mutex mu;
  static std::unordered_map<std::string, std::shared_ptr<const std::vector<uint8_t>>> made;
  std::lock_guard<std::mutex> guard(mu);
  if (auto it = made.find(stem); it != made.end()) return it->second;
  std::ifstream in(host, std::ios::binary);
  const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  auto out = raw.empty() ? nullptr : nhl::branding::PlayStationButton(raw, stem);
  if (out) {
    REXLOG_INFO("[ps-buttons] {}: PlayStation icon", stem);
    // Test: NHL_PS_BUTTONS_DUMP=<dir> also writes each redrawn icon file there
    // (scripts/e2e/ps_button_icons.ps1 makes a contact sheet of them).
    if (const char *dump = std::getenv("NHL_PS_BUTTONS_DUMP"); dump && *dump) {
      std::error_code ec;
      std::filesystem::create_directories(dump, ec);
      std::ofstream(std::filesystem::path(dump) / (stem + ".big"), std::ios::binary)
          .write(reinterpret_cast<const char *>(out->data()), std::streamsize(out->size()));
    }
  }
  made[stem] = out;
  return out;
}

}  // namespace nhl::ps_buttons
