// The Konami code in the menus (up, up, down, down, left, right, left, right, B, A on any
// controller, or the keyboard's arrows/keys through shared/input/menu_kbm.h): an easter egg that unlocks
// the secret "Piracy Screen" card background (online/client/ui/nhl_scorer_backgrounds.h,
// UnlockSecret). Nothing tells a player it exists: the background is not listed until unlocked,
// then a card reveals it (online/client/ui/nhl_scorer_banner.cpp).
//
// Watched where the guest reads the pad (shared/input/input_block.cpp), after the overlay and chat blocks,
// only outside a match (frame_pacing::InGameplay()). Each new press of a button goes in; any other
// button breaks the sequence.
//
// Env (testing): NHL_KONAMI_LOG=1 logs each press it takes in.
#pragma once

#include <cstdint>

#include <rex/input/input.h>

namespace nhl::konami {

void Sample(uint32_t user, uint32_t result, const rex::input::X_INPUT_STATE* state);

// The sequence as the match server's secret code ("UUDDLRLRBA").
inline constexpr const char* kCode = "UUDDLRLRBA";

}  // namespace nhl::konami
