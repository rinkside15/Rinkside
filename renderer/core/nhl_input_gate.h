// Shared flag between the enhancements overlay and the guest-input hook.
//
// Set true by NhlEnhancementsDialog while it is visible; read by the
// XamInputGetState override (shared/input/input_block.cpp) to neutralize the guest's
// controller input so the game ignores the pad while the user drives the
// overlay. Our overlay reads the controller via rex::input::InputSystem
// directly, which this gate does NOT affect — only the guest (xam) path is
// blocked, so menu navigation keeps working.

#pragma once

#include <atomic>

namespace nhl {

// Inline so the single definition is shared across the overlay TU and the hook
// TU without a separate .cpp.
inline std::atomic<bool> g_block_guest_input{false};
// Set by the text-chat box (online/client/ui/nhl_chat_overlay.cpp) while the player
// is typing; kept apart so the two overlays don't overwrite each other's flag.
inline std::atomic<bool> g_menu_enter{false};
inline std::atomic<bool> g_chat_typing{false};

}  // namespace nhl
