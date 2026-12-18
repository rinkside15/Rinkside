// NHL_HEADLESS=1 (test runs): the game's window is never seen (shared/diagnostics/headless.cpp).
#pragma once

namespace nhl::headless {
// On the UI thread before the SDK creates the window (OnPreSetup); nothing unless NHL_HEADLESS=1.
void InstallIfRequested();
}  // namespace nhl::headless
