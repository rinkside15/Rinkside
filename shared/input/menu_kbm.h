// Keyboard and mouse in the game's menus (shared/input/menu_kbm.cpp): keys and mouse buttons read by the
// overlay each frame (shared/renderer/core/nhl_overlay.cpp, from ImGui's input, only while the RinkSide
// menu is closed and nothing types) become controller 1's buttons while no match is on screen.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <rex/input/input.h>

namespace nhl::menu_kbm {

// The setting (launcher > Settings > Advanced controller settings, key menu_kbm): on by default.
bool Enabled();
void SetEnabled(bool on);

// Once a presented frame, from the overlay: the pad buttons the keys and mouse hold now
// (X_INPUT_GAMEPAD_* bits), wheel notches (+ up, - down), and trigger bits (1 left, 2 right).
void Feed(uint16_t buttons, float wheel, int triggers);

// Map horizontal navigation onto the game's list only on a recognized tile page.
void SetTileNavigation(bool active);
int TakeMenuSteps();
// The overlay's LOBBY tile beside a mode strip: the game's selected item there (-1: no such tile
// on screen, which also drops its focus), whether the tile has focus, and the mouse moving onto it.
void SetLobbyTile(int picked, int count);
// The item a mapped direction is stepping the game to (drawn as selected until it gets there; -1).
int NavTarget();
// An item a mapped direction asked the overlay to select in one move (online::PointAt with
// select, then a Y pulse into the main menu's handler); -1 none. Taken once.
int TakeSelectRequest();
// A real controller was used since the last call (the menus leave mouse mode).
bool TakePadActivity();
// No wheel or hover step queued or held (the overlay's thread, as Feed).
bool PulseIdle();
bool LobbyFocus();
// The overlay's two-card choice page (Team Play lobby or custom lobby): marked each painted
// frame. Left and Right move the focus between the cards; A on the second card is Y.
void MarkChoicePair();
int ChoicePairFocus();
void SetChoicePairFocus(int card);
void SetLobbyFocus(bool on);
void ReserveButtons(uint16_t mask);
void FilterButtons(rex::input::X_INPUT_STATE* state);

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
void SetTitleOverlay(bool show);
bool TitleOverlay();
bool StartQueued();
// The title took START by itself (preload) and the player has not pressed anything yet:
// the overlay keeps the title up and the game gets no input.
bool AwaitingPress();
// Asset-driven boot sequence shared with the full-screen overlay.
enum class BootScreen { Loading, Language, Legal, Title, Finished };
BootScreen Boot();
enum class MatchPhase { None, Loading, Intro, Scoreboard };
MatchPhase MatchLoading();
// The overlay requests live video only while it owns the matchup screen.
// The renderer acknowledges a frame only when it replaced the movie draw.
void RequestArena(bool enable);
// Frontend steps per call while the RinkSide menu covers the native one (shared/diagnostics/menu_probe.cpp
// hooks): 1 = normal. Set by the overlay each frame.
void SetMenuRepeat(int n);
int MenuRepeat();
bool ArenaRequested();
void PresentArena(bool ready);
bool ArenaVisible();
// The exact uniform movie requested by the team picker, including alternates.
std::string Jersey(int team);
// The jersey pages' Apt trace ("INIT TRANSITION: artAssets/jerseys/jersey_<a>_<team>_<kit>.swf"),
// logged on every change: the file open is only seen the first time a kit is shown.
void OnJerseyTrace(std::string_view text);
// The match loading hub has loaded the match and waits for START (offline modes such as Play
// Now; its trace "loadingScreenHub::showToggles"). Cleared in game or when a match loads.
bool LoadingHubReady();
// The match's loading hub has handed over to the game ("Notification.eSubState.INGAME").
bool LoadingHubLeft();
// The guest's pad read for `user`, last: on the title any button becomes START; buttons still held
// from it are hidden from the next screen until let go.
void TitleAnyButton(uint32_t user, uint32_t result, rex::input::X_INPUT_STATE* state);

}  // namespace nhl::menu_kbm
