// Advanced controller settings (launcher: Settings > Controller > Advanced controller
// settings): stick response, button remapping, rumble strength and "ignore extra
// controllers", applied where the guest reads the pad (shared/input/input_block.cpp) and in
// netplay's local sample (online/client/netplay/netplay.cpp), so a lockstep peer sees the same tuned pad.
// The idea and the curve maths come from RinkStick Pro (possum0a-pixel), which did this
// by patching the running process; here it is built in.
//
// Settings (nhl_enhancements.ini, read once at start; integers):
//   pad_ls_sens / pad_rs_sens      sensitivity x100, 100..300 (default 100)
//   pad_ls_antidz / pad_rs_antidz  anti-deadzone %, 0..35 (default 0)
//   pad_ls_outer / pad_rs_outer    outer deadzone %, 70..100 (default 100)
//   pad_ls_curve / pad_rs_curve    0 linear, 1 snappy, 2 exponential, 3 s-curve (default 0)
//   pad_remap   16 output names for A,B,X,Y,LB,RB,LT,RT,L3,R3,BACK,START,DPAD_UP,
//               DPAD_DOWN,DPAD_LEFT,DPAD_RIGHT (empty = each input is itself)
//   pad_rumble  % of the game's vibration passed on, 0..100 (default 100)
//   pad_mute_p2 1 = pads 2-4 read as unplugged (a ghost pad from Steam Input etc.)
// Defaults change nothing: a stick, the buttons or the rumble left at its defaults is
// passed through untouched.
//
// Env (testing): NHL_PAD_TUNING_LOG=1 logs each changed pad 0 sample, raw -> tuned.
#pragma once

#include <cstdint>

#include <rex/input/input.h>

namespace nhl::pad_tuning {

// Tunes pad 0's sticks, buttons and triggers in place (other pads: untouched).
void Apply(uint32_t user_index, rex::input::X_INPUT_STATE* state);

// pad_mute_p2: true when pads 1-3 should read as not connected.
bool IgnoreExtraPads();

// pad_rumble: the vibration to send instead of `in` (the same when at 100 %).
rex::input::X_INPUT_VIBRATION Rumble(const rex::input::X_INPUT_VIBRATION& in);
bool RumbleChanged();

}  // namespace nhl::pad_tuning
