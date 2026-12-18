// Observer spectator camera (spec 9 S3; a8 findings 11, 13 and 22). Three presets, cycled
// through the C9 API (the front end), or with the fallbacks: LB/RB or Q/E on the keyboard,
// and Y or Tab for the next player in "follow a player".
//   broadcast      requested id 2 with the TV override: the factory builds
//                  Camera_GameplayBroadcastTV, the class of TrueBroadcast (0xB)
//   follow puck    requested id 1 (Action)
//   follow player  requested id 6 (Be A Pro) aimed at camera state +0x490
// The requested id (NHLCameras +0x1BC) is the one camera input the sim reads, only to test
// it against 5 and 0xB (sub_834C6C90). Every preset keeps it out of {5, 0xB}, so the
// observer's sim makes the cut-ins a non-broadcast player's does. A change is applied the way
// practice code does (vfn 0x68): +0x1BC, then +0x1FD, which makes the render thread's camera
// update (vfn 0x28) call the set-main-camera function sub_834674D8 with it.
//
// sub_834665C0 (r3 = camera state *0x83C9152C) refreshes the state from the game every frame,
// including the TV override +0x430 (from cam+0x29) and the target +0x490, so both are forced
// after it returns (a8 finding 22: writing them from outside does not hold).
//
// HYPOTHESIS: id 1 frames the play around the puck; id 6 follows the player index in
// +0x490 (0-39, home 0-19), as it follows the local player on a Be A Pro copy (digest-1b C17).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <rex/hook.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/spectating/observer.h"

void CameraRefreshBody(PPCContext& ctx, uint8_t* base);  // shared/runtime/guard_patches.cpp

namespace {

constexpr uint32_t kCameras = 0x83B6DD00;  // u32: NHLCameras
constexpr uint32_t kRequested = 0x1BC;     // NHLCameras: requested main camera id
constexpr uint32_t kCurrent = 0x1C0;       // NHLCameras: current main camera id
constexpr uint32_t kLastGameplay = 0x17;   // ids 1-0x17 are gameplay cameras (0x8222ED68)
constexpr uint32_t kSetMain = 0x1FD;       // NHLCameras byte: vfn 0x28 sets the main camera
constexpr uint32_t kTvOverride = 0x430;    // camera state byte
constexpr uint32_t kTarget = 0x490;        // camera state: the followed player
constexpr int kPlayers = 40;

enum Preset { kBroadcast, kPuck, kPlayer, kPresets };
constexpr uint32_t kId[kPresets] = {2, 1, 6};
constexpr const char* kName[kPresets] = {"broadcast", "follow puck", "follow player"};

std::atomic<int> g_preset{kBroadcast};
std::atomic<int> g_target{-1};  // -1: take the game's own target when "follow player" starts
// The requested id the game had before the first override (-1: none), put back when the role
// stops so the next match as a player keeps the profile camera.
std::atomic<int64_t> g_saved{-1};

bool Focused() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}

bool Key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// Polls the real pad 0 and the keyboard (this window in front) and acts on presses.
void InputThread() {
  auto* is = static_cast<rex::input::InputSystem*>(REX_KERNEL_STATE()->emulator()->input_system());
  bool was_prev = false, was_next = false, was_player = false;
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    rex::input::X_INPUT_STATE s{};
    const bool pad = is && is->GetState(0, &s) == 0;
    const uint16_t b = pad ? static_cast<uint16_t>(s.gamepad.buttons) : uint16_t(0);
    const bool focused = Focused();
    const bool prev = (b & rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER) || (focused && Key('Q'));
    const bool next = (b & rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER) || (focused && Key('E'));
    const bool player = (b & rex::input::X_INPUT_GAMEPAD_Y) || (focused && Key(VK_TAB));
    const bool on = nhl::observer::On();
    if (on && ((prev && !was_prev) || (next && !was_next)))
      nhl::observer::SetCameraPreset((g_preset.load() + (next && !was_next ? 1 : kPresets - 1)) % kPresets);
    if (on && player && !was_player) nhl::observer::NextFollowPlayer(1);
    was_prev = prev;
    was_next = next;
    was_player = player;
  }
}

}  // namespace

namespace nhl::observer {

// The role stopped: the next role starts from broadcast; the hook puts the saved id back.
void ResetCamera() {
  g_preset.store(kBroadcast);
  g_target.store(-1);
}

int CameraPreset() { return g_preset.load(); }

void SetCameraPreset(int preset) {
  if (preset < 0 || preset >= kPresets || g_preset.exchange(preset) == preset) return;
  if (preset == kPlayer) g_target.store(-1);
  REXLOG_INFO("[observer] camera: {}", kName[preset]);
}

void NextFollowPlayer(int dir) {
  if (g_preset.load() != kPlayer) return;
  const int t = ((std::max(g_target.load(), 0) + (dir < 0 ? -1 : 1)) % kPlayers + kPlayers) % kPlayers;
  g_target.store(t);
  REXLOG_INFO("[observer] camera: following player {}", t);
}

}  // namespace nhl::observer

// Camera state refresh (render thread each frame, and the sim thread from vfn 0xC4/0x34).
// Hooked in shared/gameplay/camera_director_lock.cpp, which runs this inside its lock.
void ObserverCameraRefresh(PPCContext& ctx, uint8_t* base) {
  const uint32_t state = ctx.r3.u32;
  CameraRefreshBody(ctx, base);  // the game's, with the replay collection check (shared/runtime/guard_patches.cpp)
  if (!nhl::observer::On()) {
    if (const int64_t saved = g_saved.exchange(-1); saved >= 0)
      if (const uint32_t cams = REX_LOAD_U32(kCameras)) {
        REX_STORE_U32(cams + kRequested, uint32_t(saved));
        REX_STORE_U8(cams + kSetMain, 1);
        REXLOG_INFO("[observer] camera: back to the profile's id {}", saved);
      }
    return;
  }
  static std::once_flag input;
  std::call_once(input, [] { std::thread(InputThread).detach(); });

  const int p = g_preset.load(std::memory_order_relaxed);
  if (const uint32_t cams = REX_LOAD_U32(kCameras)) {
    // The FE's profile-camera apply (+0x1FF in vfn 0x28) sets the current id from the profile
    // option and puts +0x1BC back, so a new gameplay id there is answered too (once per change).
    static std::atomic<uint32_t> last_current{0};
    const uint32_t current = REX_LOAD_U32(cams + kCurrent);
    const bool profile = current != last_current.exchange(current) && current >= 1 &&
                         current <= kLastGameplay && current != kId[p];
    if (REX_LOAD_U32(cams + kRequested) != kId[p] || profile) {
      int64_t none = -1;
      g_saved.compare_exchange_strong(none, int64_t(REX_LOAD_U32(cams + kRequested)));
      REX_STORE_U32(cams + kRequested, kId[p]);
      REX_STORE_U8(cams + kSetMain, 1);
    }
  }
  if (p == kBroadcast) REX_STORE_U8(state + kTvOverride, 1);
  if (p == kPlayer) {
    int t = g_target.load(std::memory_order_relaxed);
    if (t < 0) {
      const int32_t game = int32_t(REX_LOAD_U32(state + kTarget));
      t = game >= 0 && game < kPlayers ? game : 0;
      g_target.store(t);
    }
    REX_STORE_U32(state + kTarget, uint32_t(t));
  }
}
