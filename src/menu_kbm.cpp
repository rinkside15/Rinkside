// Keyboard and mouse in the game's menus. The overlay feeds the held keys and mouse buttons once
// a frame (Feed); the guest's pad read (src/input_block.cpp) adds them to controller 1 (Apply)
// while the game is in its menus (frame_pacing::InGameplay() is false: a match presents every
// vblank, the menus every other one). A match is left to the controller.
//
// Mouse wheel notches become d-pad up/down presses, one press (kPressMs down, kGapMs up) a notch,
// queued so a fast spin isn't lost.

#include "src/menu_kbm.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include <rex/logging.h>

#include "renderer/core/nhl_settings.h"
#include "src/frame_pacing.h"

namespace nhl::menu_kbm {
namespace {
constexpr uint32_t kErrorSuccess = 0;
constexpr int kPressMs = 70, kGapMs = 50, kMaxQueued = 8;

std::atomic<int> g_enabled{-1};         // -1: not read from the settings yet
std::atomic<uint16_t> g_buttons{0};     // what the keys, mouse and wheel hold now
std::atomic<uint32_t> g_changes{0};     // times g_buttons changed (the packet number moves with it)

// Wheel pulses, UI thread only.
int g_queued = 0;      // notches waiting: + up, - down
int g_pulse_dir = 0;   // the notch being pressed or released now
bool g_pulse_down = false;
std::chrono::steady_clock::time_point g_pulse_at{};
float g_wheel_rest = 0.0f;  // fractional notches (touchpads)
}  // namespace

bool Enabled() {
  int v = g_enabled.load(std::memory_order_relaxed);
  if (v < 0) {
    v = nhl::LoadBool("menu_kbm", true) ? 1 : 0;
    g_enabled.store(v, std::memory_order_relaxed);
  }
  return v == 1;
}

void SetEnabled(bool on) {
  g_enabled.store(on ? 1 : 0, std::memory_order_relaxed);
  nhl::SaveSetting("menu_kbm", on ? "1" : "0");
}

void Feed(uint16_t buttons, float wheel) {
  using clock = std::chrono::steady_clock;
  const auto now = clock::now();
  g_wheel_rest += wheel;
  while (g_wheel_rest >= 1.0f) { g_wheel_rest -= 1.0f; g_queued = std::min(g_queued + 1, kMaxQueued); }
  while (g_wheel_rest <= -1.0f) { g_wheel_rest += 1.0f; g_queued = std::max(g_queued - 1, -kMaxQueued); }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_pulse_at).count();
  if (g_pulse_dir == 0 && g_queued != 0) {
    g_pulse_dir = g_queued > 0 ? 1 : -1;
    g_queued -= g_pulse_dir;
    g_pulse_down = true;
    g_pulse_at = now;
  } else if (g_pulse_dir != 0 && g_pulse_down && ms >= kPressMs) {
    g_pulse_down = false;
    g_pulse_at = now;
  } else if (g_pulse_dir != 0 && !g_pulse_down && ms >= kGapMs) {
    g_pulse_dir = 0;
  }
  if (g_pulse_dir != 0 && g_pulse_down)
    buttons |= g_pulse_dir > 0 ? rex::input::X_INPUT_GAMEPAD_DPAD_UP : rex::input::X_INPUT_GAMEPAD_DPAD_DOWN;
  if (!Enabled()) buttons = 0;
  if (g_buttons.exchange(buttons, std::memory_order_relaxed) != buttons) {
    g_changes.fetch_add(1, std::memory_order_relaxed);
    static const bool log = [] { const char* v = std::getenv("NHL_MENU_KBM_LOG"); return v && *v == '1'; }();
    if (log) REXLOG_INFO("[menu-kbm] keys/mouse now {:04X} (wheel {:.2f})", buttons, wheel);
  }
}

void Apply(uint32_t user, uint32_t* result, rex::input::X_INPUT_STATE* state) {
  if (user != 0 || !state || !result) return;
  // NHL_MENU_KBM_LOG=1 (scripts/e2e/menu_kbm_test.ps1): each new set of buttons the game is handed.
  static const bool log = [] { const char* v = std::getenv("NHL_MENU_KBM_LOG"); return v && *v == '1'; }();
  static std::atomic<uint16_t> logged{0};
  uint16_t buttons = g_buttons.load(std::memory_order_relaxed);
  if (nhl::frame_pacing::InGameplay()) buttons = 0;
  if (log && logged.exchange(buttons, std::memory_order_relaxed) != buttons && buttons)
    REXLOG_INFO("[menu-kbm] controller 1 gets buttons={:04X} from the keyboard/mouse", buttons);
  // No controller: the keyboard is controller 1, connected from the start (the game only listens
  // to pads it was told are there; see StandsIn and the capabilities hook in src/netplay_hooks.cpp).
  if (*result != kErrorSuccess) {
    if (!Enabled()) return;
    std::memset(state, 0, sizeof(*state));
    *result = kErrorSuccess;
  }
  if (!buttons) {
    state->packet_number = uint32_t(state->packet_number) + g_changes.load(std::memory_order_relaxed);
    return;
  }
  state->gamepad.buttons = uint16_t(uint16_t(state->gamepad.buttons) | buttons);
  // A new packet number with every change, so the game sees each press and release.
  state->packet_number = uint32_t(state->packet_number) + g_changes.load(std::memory_order_relaxed);
}

// --- PRESS START takes any button ---
namespace {
std::atomic<bool> g_title{false};
std::atomic<uint16_t> g_hidden[4];  // held when the title left: hidden until released
std::atomic<uint16_t> g_on_title_held[4];
}  // namespace

bool OnTitle() { return g_title.load(std::memory_order_relaxed); }

void OnAssetOpen(const char* path, size_t size) {
  const std::string_view p(path, size);
  auto has = [&](std::string_view s) {
    return std::search(p.begin(), p.end(), s.begin(), s.end(), [](char a, char b) {
             return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
           }) != p.end();
  };
  if (has("03_pressstart.big")) {
    if (!g_title.exchange(true)) REXLOG_INFO("[menu-kbm] PRESS START: any button starts");
    return;
  }
  // The title's own files, then the first front-end file after it: START was taken.
  if (!g_title.load(std::memory_order_relaxed) || !(has("fe\\") || has("fe/")) || has("pressstart") ||
      has("titlebackground"))
    return;
  if (g_title.exchange(false)) {
    for (int i = 0; i < 4; ++i) g_hidden[i].store(g_on_title_held[i].load(std::memory_order_relaxed));
    REXLOG_INFO("[menu-kbm] PRESS START left");
  }
}

void TitleAnyButton(uint32_t user, uint32_t result, rex::input::X_INPUT_STATE* state) {
  if (user >= 4 || !state || result != kErrorSuccess) return;
  using namespace rex::input;
  const uint16_t real = uint16_t(state->gamepad.buttons);
  if (g_title.load(std::memory_order_relaxed)) {
    const bool any = (real & ~X_INPUT_GAMEPAD_GUIDE) != 0 || uint8_t(state->gamepad.left_trigger) > 128 ||
                     uint8_t(state->gamepad.right_trigger) > 128;
    g_on_title_held[user].store(real, std::memory_order_relaxed);
    if (any) {
      state->gamepad.buttons = uint16_t(X_INPUT_GAMEPAD_START);
      state->gamepad.left_trigger = 0;
      state->gamepad.right_trigger = 0;
    }
    return;
  }
  uint16_t hidden = g_hidden[user].load(std::memory_order_relaxed);
  if (!hidden) return;
  hidden &= real;  // released buttons are the game's again
  g_hidden[user].store(hidden, std::memory_order_relaxed);
  state->gamepad.buttons = uint16_t(real & ~hidden);
}

}  // namespace nhl::menu_kbm
