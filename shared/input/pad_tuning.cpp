// Advanced controller settings: see shared/input/pad_tuning.h.

#include "shared/input/pad_tuning.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>

#include <rex/logging.h>

#include "shared/renderer/core/nhl_settings.h"

namespace nhl::pad_tuning {
namespace {

using namespace rex::input;

enum Curve { kLinear = 0, kSnappy = 1, kExponential = 2, kSCurve = 3 };

struct Stick {
  float sens = 1.0f, anti = 0.0f, outer = 1.0f;
  int curve = kLinear;
  bool Identity() const { return sens == 1.0f && anti == 0.0f && outer == 1.0f && curve == kLinear; }
};

// The 16 inputs, in pad_remap order. LT/RT are the analog triggers.
constexpr int kInputs = 16;
constexpr int kLT = 6, kRT = 7;
constexpr uint8_t kTriggerThreshold = 30;  // XInput's XINPUT_GAMEPAD_TRIGGER_THRESHOLD
constexpr const char* kNames[kInputs] = {"A",  "B",  "X",    "Y",     "LB",      "RB",        "LT",        "RT",
                                         "L3", "R3", "BACK", "START", "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT"};
constexpr uint16_t kBits[kInputs] = {
    X_INPUT_GAMEPAD_A,          X_INPUT_GAMEPAD_B,           X_INPUT_GAMEPAD_X,         X_INPUT_GAMEPAD_Y,
    X_INPUT_GAMEPAD_LEFT_SHOULDER, X_INPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
    X_INPUT_GAMEPAD_LEFT_THUMB, X_INPUT_GAMEPAD_RIGHT_THUMB, X_INPUT_GAMEPAD_BACK,      X_INPUT_GAMEPAD_START,
    X_INPUT_GAMEPAD_DPAD_UP,    X_INPUT_GAMEPAD_DPAD_DOWN,   X_INPUT_GAMEPAD_DPAD_LEFT, X_INPUT_GAMEPAD_DPAD_RIGHT};

struct Config {
  Stick left, right;
  std::array<int, kInputs> remap{};  // input -> output index
  bool remapped = false;
  int rumble = 100;
  bool mute_p2 = false;
  bool log = false;
};

Stick LoadStick(const char* prefix) {
  const std::string p = prefix;
  Stick s;
  s.sens = nhl::LoadInt(p + "_sens", 100, 100, 300) / 100.0f;
  s.anti = nhl::LoadInt(p + "_antidz", 0, 0, 35) / 100.0f;
  s.outer = nhl::LoadInt(p + "_outer", 100, 70, 100) / 100.0f;
  s.curve = nhl::LoadInt(p + "_curve", kLinear, kLinear, kSCurve);
  return s;
}

int IndexOf(const std::string& name) {
  for (int i = 0; i < kInputs; ++i)
    if (name == kNames[i]) return i;
  return -1;
}

const Config& C() {
  static const Config c = [] {
    Config c;
    c.left = LoadStick("pad_ls");
    c.right = LoadStick("pad_rs");
    for (int i = 0; i < kInputs; ++i) c.remap[i] = i;
    // A bad or short list keeps the inputs it doesn't name as themselves.
    const std::string list = nhl::LoadString("pad_remap", "");
    int at = 0;
    for (size_t pos = 0; pos <= list.size() && at < kInputs && !list.empty(); ++at) {
      size_t comma = list.find(',', pos);
      if (comma == std::string::npos) comma = list.size();
      const int out = IndexOf(list.substr(pos, comma - pos));
      if (out >= 0) c.remap[at] = out;
      pos = comma + 1;
    }
    for (int i = 0; i < kInputs; ++i) c.remapped |= c.remap[i] != i;
    c.rumble = nhl::LoadInt("pad_rumble", 100, 0, 100);
    c.mute_p2 = nhl::LoadBool("pad_mute_p2", false);
    const char* v = std::getenv("NHL_PAD_TUNING_LOG");
    c.log = v && *v == '1';
    if (!c.left.Identity() || !c.right.Identity() || c.remapped || c.rumble != 100 || c.mute_p2) {
      std::string map;
      for (int i = 0; i < kInputs; ++i)
        if (c.remap[i] != i) map += std::string(map.empty() ? "" : " ") + kNames[i] + "->" + kNames[c.remap[i]];
      REXLOG_INFO("[pad] advanced controller settings: left {:.2f}x/{:.0f}%/{:.0f}%/curve {}, right "
                  "{:.2f}x/{:.0f}%/{:.0f}%/curve {}, remap [{}], rumble {}%, extra pads {}",
                  c.left.sens, c.left.anti * 100, c.left.outer * 100, c.left.curve, c.right.sens,
                  c.right.anti * 100, c.right.outer * 100, c.right.curve, map, c.rumble,
                  c.mute_p2 ? "ignored" : "kept");
    }
    return c;
  }();
  return c;
}

// RinkStick's stick model: radial, so the direction is kept and only the distance from
// the centre is reshaped. A 5 % physical deadzone, then the outer deadzone stretch,
// anti-deadzone floor, sensitivity, curve.
void TuneStick(const Stick& s, int16_t& x, int16_t& y) {
  constexpr float kPhysical = 0.05f;
  const float nx = std::clamp(x / 32767.0f, -1.0f, 1.0f);
  const float ny = std::clamp(y / 32767.0f, -1.0f, 1.0f);
  const float r = std::hypot(nx, ny);
  if (r <= kPhysical) {
    x = y = 0;
    return;
  }
  const float outer = std::max(kPhysical + 0.05f, s.outer);
  const float rel = std::clamp((r - kPhysical) / (outer - kPhysical), 0.0f, 1.0f);
  float out = std::min(1.0f, (s.anti + (1.0f - s.anti) * rel) * s.sens);
  switch (s.curve) {
    case kSnappy: out = std::pow(out, 0.65f); break;
    case kExponential: out = std::pow(out, 1.8f); break;
    case kSCurve: {
      const auto sig = [](float t) { return 1.0f / (1.0f + std::exp(-6.0f * (t - 0.5f))); };
      out = (sig(out) - sig(0.0f)) / (sig(1.0f) - sig(0.0f));
      break;
    }
    default: break;
  }
  out = std::clamp(out, 0.0f, 1.0f);
  const float scale = out / r;
  x = int16_t(std::clamp(std::lround(nx * scale * 32767.0f), -32767l, 32767l));
  y = int16_t(std::clamp(std::lround(ny * scale * 32767.0f), -32767l, 32767l));
}

}  // namespace

void Apply(uint32_t user_index, X_INPUT_STATE* state) {
  const Config& c = C();
  if (user_index != 0 || !state) return;
  if (c.left.Identity() && c.right.Identity() && !c.remapped) return;
  X_INPUT_GAMEPAD& pad = state->gamepad;
  const uint16_t buttons = pad.buttons;
  const uint8_t lt = pad.left_trigger, rt = pad.right_trigger;
  int16_t lx = pad.thumb_lx, ly = pad.thumb_ly, rx = pad.thumb_rx, ry = pad.thumb_ry;
  const int16_t raw[4] = {lx, ly, rx, ry};
  if (!c.left.Identity()) TuneStick(c.left, lx, ly);
  if (!c.right.Identity()) TuneStick(c.right, rx, ry);
  uint16_t out_buttons = buttons;
  uint8_t out_lt = lt, out_rt = rt;
  if (c.remapped) {
    // Each input's value (a trigger's travel, a button's 0/255) goes to its output: a
    // trigger output takes the strongest, a button output is pressed past the game's
    // trigger threshold. Buttons outside the 16 (Guide) are kept.
    uint16_t known = 0;
    for (uint16_t b : kBits) known |= b;
    out_buttons = uint16_t(buttons & ~known);
    out_lt = out_rt = 0;
    for (int i = 0; i < kInputs; ++i) {
      const uint8_t v = i == kLT ? lt : i == kRT ? rt : (buttons & kBits[i]) ? 255 : 0;
      const int o = c.remap[i];
      if (o == kLT) out_lt = std::max(out_lt, v);
      else if (o == kRT) out_rt = std::max(out_rt, v);
      else if (v > kTriggerThreshold) out_buttons |= kBits[o];
    }
  }
  pad.buttons = out_buttons;
  pad.left_trigger = out_lt;
  pad.right_trigger = out_rt;
  pad.thumb_lx = lx;
  pad.thumb_ly = ly;
  pad.thumb_rx = rx;
  pad.thumb_ry = ry;
  if (c.log) {
    static thread_local std::array<int, 7> last{};
    const std::array<int, 7> key{buttons, lt, rt, raw[0], raw[1], raw[2], raw[3]};
    if (key != last) {
      last = key;
      REXLOG_INFO("[pad] raw buttons={:04x} lt={} rt={} ls=({},{}) rs=({},{}) -> buttons={:04x} lt={} rt={} "
                  "ls=({},{}) rs=({},{})",
                  buttons, lt, rt, raw[0], raw[1], raw[2], raw[3], out_buttons, out_lt, out_rt, lx, ly, rx, ry);
    }
  }
}

bool IgnoreExtraPads() { return C().mute_p2; }

bool RumbleChanged() { return C().rumble != 100; }

X_INPUT_VIBRATION Rumble(const X_INPUT_VIBRATION& in) {
  X_INPUT_VIBRATION out = in;
  const int pct = C().rumble;
  if (pct == 100) return out;
  out.left_motor_speed = uint16_t(uint32_t(uint16_t(in.left_motor_speed)) * pct / 100);
  out.right_motor_speed = uint16_t(uint32_t(uint16_t(in.right_motor_speed)) * pct / 100);
  return out;
}

}  // namespace nhl::pad_tuning
