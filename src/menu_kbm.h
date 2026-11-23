// Keyboard and mouse in the game's menus (src/menu_kbm.cpp): keys and mouse buttons read by the
// overlay each frame (renderer/core/nhl_overlay.cpp, from ImGui's input, only while the RinkSide
// menu is closed and nothing types) become controller 1's buttons while no match is on screen.
#pragma once

#include <cstddef>
#include <cstdint>

#include <rex/input/input.h>

namespace nhl::menu_kbm {

// The setting (launcher > Settings > Advanced controller settings, key menu_kbm): on by default.
bool Enabled();
void SetEnabled(bool on);

// Once a presented frame, from the overlay: the pad buttons the keys and mouse hold now
// (X_INPUT_GAMEPAD_* bits), and the mouse wheel's notches this frame (+ up, - down).
void Feed(uint16_t buttons, float wheel);

// With the setting on, an empty controller-1 slot is the keyboard's: reported connected.
inline bool StandsIn(uint32_t user) { return user == 0 && Enabled(); }

// The guest's pad read for `user` (after the real pad): in the menus, the held keys are added to
// controller 1; with no controller there, the keyboard is controller 1, connected, so a keyboard
// alone works.
void Apply(uint32_t user, uint32_t* result, rex::input::X_INPUT_STATE* state);

// PRESS START takes any button: from the title screen's opening (03_pressstart.big) to the next
// front-end file the game opens (its START reply), any button, trigger or key is START.
void OnAssetOpen(const char* path, size_t size);
bool OnTitle();
// The guest's pad read for `user`, last: on the title any button becomes START; buttons still held
// from it are hidden from the next screen until let go.
void TitleAnyButton(uint32_t user, uint32_t result, rex::input::X_INPUT_STATE* state);

}  // namespace nhl::menu_kbm
