#include "renderer/core/nhl_overlay.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>

#include "renderer/core/nhl_input_gate.h"
#include "renderer/core/nhl_present_pacing.h"
#include "renderer/core/nhl_settings.h"
#include "renderer/core/rinkside_style.h"
#include "src/account.h"
#include "src/online/online.h"

namespace {
// Unfocused windows can be throttled by Windows and the GPU driver, so frame
// rate reports say whether the game had focus. (<windows.h> already comes in
// through the SDK headers above.)
bool GameHasFocus() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}
}  // namespace

// SDK GPU cvars driven by the cheap-win knobs. draw_resolution_scale_* are
// defined in the SDK texture cache and read at backend init (VulkanTextureCache::
// Create) — changing them live does NOT reallocate the internal buffers, so the
// supersampling slider is restart-required (labelled as such in the UI).
REXCVAR_DECLARE(int32_t, draw_resolution_scale_x);
REXCVAR_DECLARE(int32_t, anisotropic_override);
REXCVAR_DECLARE(int32_t, draw_resolution_scale_y);
REXCVAR_DECLARE(bool, vsync);

// Bilinear filtering for guest depth/shadow maps (SDK texture cache). Read
// per-draw, so toggling it takes effect immediately — no restart.
REXCVAR_DECLARE(bool, shadow_filter_linear);
// Extra depth-domain blur passes on depth/shadow maps (0..4). Read per texture
// upload, so it takes effect within a frame or two — no restart.
REXCVAR_DECLARE(int32_t, shadow_softness);

// NHL Legacy color-grade post-process cvars (defined in the SDK Vulkan command
// processor; applied in place on the guest-output image right after the swap
// gamma-apply). All hot-reloadable, so slider edits take effect on the next
// present. Defaults are identity, so the pass is a no-op until enabled.
REXCVAR_DECLARE(bool, present_grade_enable);
REXCVAR_DECLARE(double, present_grade_exposure);
REXCVAR_DECLARE(double, present_grade_contrast);
REXCVAR_DECLARE(double, present_grade_saturation);
REXCVAR_DECLARE(double, present_grade_brightness);
REXCVAR_DECLARE(double, present_grade_temperature);
REXCVAR_DECLARE(double, present_grade_tint);
REXCVAR_DECLARE(double, present_grade_tonemap);

// AMD FidelityFX present-time scaler cvars (UI/Presenter). These only exist when
// the SDK is built with REXGLUE_ENABLE_FIDELITYFX=ON — the same switch that
// defines REX_HAS_FIDELITYFX_SDK (exported as an interface compile-def), so this
// whole control surface compiles in lockstep with the SDK's capability.
#if defined(REX_HAS_FIDELITYFX_SDK)
REXCVAR_DECLARE(std::string, present_effect);
REXCVAR_DECLARE(double, present_cas_additional_sharpness);
REXCVAR_DECLARE(double, present_fsr_sharpness_reduction);
#endif

namespace nhl::ui {

namespace {
ImFont* g_menu_font = nullptr;      // Segoe UI (AddFonts)
ImFont* g_menu_semibold = nullptr;  // Segoe UI Semibold, for section titles

// The menu is laid out for a 1080p window and grows with taller ones.
constexpr float kMenuFontSize = 20.0f;
float g_menu_scale = 1.0f;
float U(float v) { return v * g_menu_scale; }

// Standard XInput button bits (mirror rex::input::X_INPUT_GAMEPAD_*); the app
// fills PadState::buttons with these same values.
constexpr uint16_t kPadDpadUp = 0x0001;
constexpr uint16_t kPadDpadDown = 0x0002;
constexpr uint16_t kPadDpadLeft = 0x0004;
constexpr uint16_t kPadDpadRight = 0x0008;
constexpr uint16_t kPadStart = 0x0010;
constexpr uint16_t kPadBack = 0x0020;
constexpr uint16_t kPadLShoulder = 0x0100;
constexpr uint16_t kPadRShoulder = 0x0200;
constexpr uint16_t kPadGuide = 0x0400;
constexpr uint16_t kPadA = 0x1000;
constexpr uint16_t kPadB = 0x2000;
constexpr uint16_t kPadX = 0x4000;
constexpr uint16_t kPadY = 0x8000;
constexpr int kInviteRows = 7;  // invite list rows on screen; it scrolls past that
}  // namespace

NhlEnhancementsDialog::NhlEnhancementsDialog(rex::ui::ImGuiDrawer* drawer,
                                             std::function<PadState()> poll_pad,
                                             std::function<PerfSnapshot()> perf,
                                             std::function<void()> on_exit,
                                             std::function<void(int)> set_display_mode,
                                             std::function<int()> display_mode,
                                             std::function<void(int, int)> set_window_size,
                                             ITunableStore* tunables,
                                             std::function<void()> dev_scan_stick_list)
    : rex::ui::ImGuiDialog(drawer),
      poll_pad_(std::move(poll_pad)),
      perf_(std::move(perf)),
      on_exit_(std::move(on_exit)),
      set_display_mode_(std::move(set_display_mode)),
      display_mode_(std::move(display_mode)),
      set_window_size_(std::move(set_window_size)),
      tunables_(tunables),
      dev_scan_stick_list_(std::move(dev_scan_stick_list)) {
  // Keyboard fallback toggle. Backed by a "Keybinds" cvar so it is rebindable
  // and appears in the SDK settings overlay (F4). The base ReXApp::OnKeyDown
  // dispatches registered binds via ProcessKeyEvent.
  rex::ui::RegisterBind("bind_nhl_overlay", "F1",
                        "Toggle NHL enhancements overlay",
                        [this] { visible_ = !visible_; });
  // Windowed <-> the fullscreen kind last used (borderless or fullscreen), live
  // and remembered (as the Display combo below).
  rex::ui::RegisterBind("bind_nhl_fullscreen", "F11", "Toggle fullscreen", [this] {
    if (!set_display_mode_ || !display_mode_) return;
    set_display_mode_(display_mode_() == nhl::kWindowed ? nhl::LoadFullscreenKind() : nhl::kWindowed);
  });
  show_fps_ = nhl::LoadShowFps(/*fallback=*/true);
  show_ping_ = nhl::LoadShowPing();
  hud_corner_ = nhl::LoadHudCorner();
  hud_box_ = nhl::LoadHudBox();
  hud_details_ = nhl::LoadHudDetails();
  rex::ui::RegisterBind("bind_nhl_fps_counter", "F2", "Toggle FPS counter", [this] {
    show_fps_ = !show_fps_;
    nhl::SaveShowFps(show_fps_);
  });
}

void NhlEnhancementsDialog::UpdatePresentStats() {
  const auto now = std::chrono::steady_clock::now();
  if (present_window_start_ == std::chrono::steady_clock::time_point{}) {
    present_window_start_ = now;
    last_present_ = now;
  }
  // The window is also repainted without a new game frame (UI redraws), so a
  // present counts as a frame only when the game has swapped since the last
  // counted one.
  ++present_window_paints_;
  const uint64_t swaps = perf_ ? perf_().swaps_live : 0;
  if (swaps != last_present_swaps_ || !perf_) {
    last_present_swaps_ = swaps;
    nhl::graphics::NotePresentedSwap(swaps);
    const double frame_ms =
        std::chrono::duration<double, std::milli>(now - last_present_).count();
    last_present_ = now;
    present_window_max_ms_ = std::max(present_window_max_ms_, frame_ms);
    ++present_window_frames_;
  }
  const double elapsed = std::chrono::duration<double>(now - present_window_start_).count();
  if (elapsed >= 1.0) {
    presented_fps_ = double(present_window_frames_) / elapsed;
    repaint_fps_ = double(present_window_paints_) / elapsed;
    presented_max_ms_ = present_window_max_ms_;
    REXLOG_INFO("[nhl-present] fps={:.1f} max_ms={:.1f} paints={:.1f} focus={}", presented_fps_,
                presented_max_ms_, repaint_fps_, GameHasFocus() ? 1 : 0);
    present_window_start_ = now;
    present_window_frames_ = 0;
    present_window_paints_ = 0;
    present_window_max_ms_ = 0.0;
  }
}

// The corner readout: FPS, the ping to the server, and (optional) frame-time
// details. Plain text with a shadow by default, drawn behind the menus so it
// never covers them; a box behind it is an option.
void NhlEnhancementsDialog::DrawFpsCounter(ImGuiIO& io) {
  struct Line {
    std::string text;
    ImU32 color;
  };
  std::vector<Line> lines;
  const ImU32 dim = IM_COL32(205, 212, 222, 200);
  if (show_fps_ && presented_fps_ > 0.0) {
    // Green at or above 144, amber from 60, red below.
    const ImU32 color = presented_fps_ >= 143.0  ? IM_COL32(115, 242, 115, 255)
                        : presented_fps_ >= 59.0 ? IM_COL32(255, 209, 89, 255)
                                                 : IM_COL32(255, 115, 102, 255);
    lines.push_back({fmt::format("{:.0f} FPS", presented_fps_), color});
    if (hud_details_) {
      lines.push_back({fmt::format("slowest {:.1f} ms", presented_max_ms_), dim});
      const PerfSnapshot p = perf_ ? perf_() : PerfSnapshot{};
      if (p.valid && p.frames_total > 0) {
        lines.push_back({fmt::format("game {:.0f} fps, {:.0f} draws", p.fps, p.draws_per_frame), dim});
      }
    }
  }
  if (show_ping_) {
    const int ping = nhl::online::ServerPingMs();
    if (ping >= 0) {
      const ImU32 color = ping < 80    ? IM_COL32(115, 242, 115, 255)
                          : ping < 150 ? IM_COL32(255, 209, 89, 255)
                                       : IM_COL32(255, 115, 102, 255);
      lines.push_back({fmt::format("Ping {} ms", ping), color});
    } else if (ping == -2) {
      lines.push_back({"Ping: no answer", IM_COL32(255, 115, 102, 255)});
    }
  }
  if (lines.empty()) return;

  ImFont* font = ImGui::GetFont();
  const float size = ImGui::GetFontSize();
  const float gap = 2.0f, margin = 12.0f, pad = hud_box_ ? 7.0f : 0.0f;
  float width = 0.0f, height = 0.0f;
  for (const Line& l : lines) {
    width = std::max(width, font->CalcTextSizeA(size, FLT_MAX, 0.0f, l.text.c_str()).x);
    height += size + gap;
  }
  height -= gap;
  const bool right = hud_corner_ == nhl::kHudTopRight || hud_corner_ == nhl::kHudBottomRight;
  const bool bottom = hud_corner_ == nhl::kHudBottomLeft || hud_corner_ == nhl::kHudBottomRight;
  const float x0 = right ? io.DisplaySize.x - margin - pad * 2 - width : margin;
  const float y0 = bottom ? io.DisplaySize.y - margin - pad * 2 - height : margin;
  ImDrawList* draw = ImGui::GetBackgroundDrawList();
  if (hud_box_) {
    draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + width + pad * 2, y0 + height + pad * 2),
                        IM_COL32(10, 14, 20, 150), 6.0f);
  }
  float y = y0 + pad;
  for (const Line& l : lines) {
    // Lines line up on the side of the screen edge they sit against.
    const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, l.text.c_str()).x;
    const float x = right ? x0 + pad + width - w : x0 + pad;
    if (!hud_box_) draw->AddText(font, size, ImVec2(x + 1.0f, y + 1.0f), IM_COL32(0, 0, 0, 190), l.text.c_str());
    draw->AddText(font, size, ImVec2(x, y), l.color, l.text.c_str());
    y += size + gap;
  }
}

NhlEnhancementsDialog::~NhlEnhancementsDialog() {
  rex::ui::UnregisterBind("bind_nhl_overlay");
  rex::ui::UnregisterBind("bind_nhl_fullscreen");
  // Never leave the guest with input blocked if we're torn down while open.
  nhl::g_block_guest_input.store(false, std::memory_order_relaxed);
}

void NhlEnhancementsDialog::FeedGamepadNav(ImGuiIO& io, const PadState& pad) {
  // ImGui reads these from its input queue on the next NewFrame() (one frame of
  // latency, imperceptible). Feed digital buttons at level (ImGui derives edges)
  // and the left stick as analog so nav movement + slider tweaking both work.
  // ImGui face-button naming is positional: FaceDown = bottom = Xbox A (activate),
  // FaceRight = right = Xbox B (cancel).
  io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (pad.buttons & kPadDpadUp) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (pad.buttons & kPadDpadDown) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (pad.buttons & kPadDpadLeft) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (pad.buttons & kPadDpadRight) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadFaceDown, (pad.buttons & kPadA) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadFaceRight, (pad.buttons & kPadB) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, (pad.buttons & kPadX) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadFaceUp, (pad.buttons & kPadY) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadL1, (pad.buttons & kPadLShoulder) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadR1, (pad.buttons & kPadRShoulder) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadStart, (pad.buttons & kPadStart) != 0);
  io.AddKeyEvent(ImGuiKey_GamepadBack, (pad.buttons & kPadBack) != 0);

  // Left stick -> directional analog nav (deadzoned). Each direction is a
  // separate 0..1 magnitude key.
  constexpr float kDeadzone = 0.25f;
  auto analog = [&io](ImGuiKey key, float v) {
    const float m = v > kDeadzone ? v : 0.0f;
    io.AddKeyAnalogEvent(key, m > 0.0f, m);
  };
  analog(ImGuiKey_GamepadLStickLeft, -pad.lx);
  analog(ImGuiKey_GamepadLStickRight, pad.lx);
  analog(ImGuiKey_GamepadLStickUp, pad.ly);
  analog(ImGuiKey_GamepadLStickDown, -pad.ly);
}

void NhlEnhancementsDialog::OnDraw(ImGuiIO& io) {
  // Runs every presented frame (the dialog is always registered), so this is
  // also where frames reaching the screen are counted.
  UpdatePresentStats();
  if (show_fps_ || show_ping_) DrawFpsCounter(io);
  // Poll the pad and toggle on the Guide/PS button's rising edge — this works
  // while hidden, so the button both opens AND closes the overlay.
  PadState pad;
  if (poll_pad_) {
    pad = poll_pad_();
    const bool guide = (pad.buttons & kPadGuide) != 0;
    if (guide && !prev_guide_) {
      visible_ = !visible_;
      if (!visible_) {
        confirm_exit_ = false;  // reset the exit confirm when closing
      }
    }
    prev_guide_ = guide;
  }
  // ImGui discards queued gamepad events unless the backend reports a pad.
  if (pad.connected) {
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
  } else {
    io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
  }
  // Block the guest's controller input while the overlay or one of its prompts is
  // open (the game keeps running but ignores the pad — see src/input_block.cpp).
  // Stored once, every frame, so it clears as soon as they close and never drops
  // for a moment while one shows.
  const bool prompt = !visible_ && (DrawInvitePicker(io, pad) || DrawInvitePrompt(io, pad));
  nhl::g_block_guest_input.store(visible_ || prompt, std::memory_order_relaxed);
  // Engine tunables only play in games against a friend: write the overrides
  // live while in one and the stock values otherwise (ranked, public, offline).
  const bool friend_game = nhl::online::InFriendGame();
  if (tunables_ && tunables_->GetState() == ITunableStore::State::kReady &&
      friend_game != tunables_live_) {
    tunables_->SetApplied(friend_game);
    tunables_live_ = friend_game;
  }
  // Opening the menu refreshes the account tabs (once, on the opening frame).
  const bool opened = visible_ && !was_visible_;
  was_visible_ = visible_;
  if (!visible_) return;
  const bool game_invite_waiting = nhl::online::Enabled() && nhl::online::PendingInvite(nullptr);

  // Enable + feed gamepad navigation while the menu is open so it is fully
  // controller-drivable (no mouse needed); the guest gets no pad input meanwhile.
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  FeedGamepadNav(io, pad);

  if (opened && nhl::account::Available()) {
    nhl::account::RefreshProfile();
    nhl::account::RefreshFriends();
    friends_polled_at_ = ImGui::GetTime();
  }

  // RinkSide's launcher look, for this window only (the SDK's own dialogs and the
  // chat box keep theirs).
  ImGuiStyle saved_style = ImGui::GetStyle();
  g_menu_scale = std::clamp(io.DisplaySize.y / 1080.0f, 1.0f, 2.0f);
  ImGuiStyle& style = ImGui::GetStyle();
  rinkside::ApplyStyle(style);
  style.ScaleAllSizes(g_menu_scale);
  ImGui::PushFont(g_menu_font, U(kMenuFontSize));

  const ImVec2 size(std::min(U(760), io.DisplaySize.x * 0.92f),
                    std::min(U(620), io.DisplaySize.y * 0.9f));
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                          ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(size, ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(0.96f);
  if (ImGui::Begin("##rinkside_menu", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                       ImGuiWindowFlags_NoMove)) {
    ImGui::TextColored(ImVec4(0.35f, 0.84f, 0.95f, 1), "RINKSIDE");
    ImGui::SameLine();
    ImGui::TextDisabled("Game paused for input while this menu is open  -  F1 / Guide to close");
    ImGui::Spacing();
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2;
    if (ImGui::BeginTabBar("##rinkside_tabs")) {
      if (ImGui::BeginTabItem("Graphics")) {
        ImGui::BeginChild("##graphics", ImVec2(0, -footer));
        DrawGraphicsTab();
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      const char* friends_label = game_invite_waiting ? "Friends (Invite)" : "Friends";
      const ImGuiTabItemFlags friends_flags = opened && game_invite_waiting
                                                   ? ImGuiTabItemFlags_SetSelected
                                                   : ImGuiTabItemFlags_None;
      if (ImGui::BeginTabItem(friends_label, nullptr, friends_flags)) {
        ImGui::BeginChild("##friends", ImVec2(0, -footer));
        DrawFriendsTab();
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Profile")) {
        ImGui::BeginChild("##profile", ImVec2(0, -footer));
        DrawProfileTab();
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      const char* dev_overlays = std::getenv("NHL_DEV_OVERLAYS");
      if (dev_overlays && std::strcmp(dev_overlays, "1") == 0 &&
          ImGui::BeginTabItem("Developer")) {
        ImGui::BeginChild("##developer", ImVec2(0, -footer));
        DrawDeveloperTab(friend_game);
        ImGui::EndChild();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
    DrawFooter();
  }
  ImGui::End();
  ImGui::PopFont();
  ImGui::GetStyle() = saved_style;
}

namespace {
constexpr ImVec4 kRestartColor(1.0f, 0.85f, 0.3f, 1.0f);

// Label column + fixed-width control, as on the launcher's Graphics page.
void Row(const char* label) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine(U(190));
  ImGui::SetNextItemWidth(U(300));
}

void RestartTag() {
  ImGui::SameLine();
  ImGui::TextColored(kRestartColor, "restart");
}
}  // namespace

void NhlEnhancementsDialog::AddFonts(ImFontAtlas* atlas) {
  ImFontConfig config;
  config.OversampleH = 2;
  config.OversampleV = 2;
  constexpr const char* kRegular = "C:\\Windows\\Fonts\\segoeui.ttf";
  constexpr const char* kSemibold = "C:\\Windows\\Fonts\\seguisb.ttf";
  if (std::filesystem::exists(kRegular)) {
    g_menu_font = atlas->AddFontFromFileTTF(kRegular, 20.0f, &config, atlas->GetGlyphRangesDefault());
  }
  if (std::filesystem::exists(kSemibold)) {
    g_menu_semibold =
        atlas->AddFontFromFileTTF(kSemibold, 20.0f, &config, atlas->GetGlyphRangesDefault());
  }
}

void NhlEnhancementsDialog::DrawCounterSettings() {
  rinkside::Section("ON-SCREEN COUNTER", g_menu_semibold);
  Row("FPS (F2)");
  if (ImGui::Checkbox("##hud_fps", &show_fps_)) nhl::SaveShowFps(show_fps_);
  Row("Ping to server");
  if (ImGui::Checkbox("##hud_ping", &show_ping_)) nhl::SaveShowPing(show_ping_);
  Row("Position");
  static const char* const kCorners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
  if (ImGui::Combo("##hud_corner", &hud_corner_, kCorners, IM_ARRAYSIZE(kCorners))) {
    nhl::SaveHudCorner(hud_corner_);
  }
  Row("Background box");
  if (ImGui::Checkbox("##hud_box", &hud_box_)) nhl::SaveHudBox(hud_box_);
  Row("Frame details");
  if (ImGui::Checkbox("##hud_details", &hud_details_)) nhl::SaveHudDetails(hud_details_);
  if (show_ping_ && nhl::online::ServerPingMs() == -1) {
    ImGui::TextDisabled("The ping shows when you're playing online.");
  }
}

void NhlEnhancementsDialog::DrawGraphicsTab() {
  // Performance: frames shown on screen (overlay present count) and the game's
  // own frame rate (Vulkan IssueSwap tap).
  const PerfSnapshot p = perf_ ? perf_() : PerfSnapshot{};
  if (presented_fps_ > 0.0) {
    ImGui::TextDisabled("On screen: %.0f FPS, slowest frame %.1f ms", presented_fps_,
                        presented_max_ms_);
  }
  if (p.valid && p.frames_total > 0) {
    ImGui::TextDisabled("Game: %.0f FPS  (%.1f ms per frame)", p.fps, p.frame_ms);
  }
  DrawCounterSettings();

  rinkside::Section("FRAME RATE", g_menu_semibold);
  {
    static const int kCaps[] = {0, 60, 120, 144, 165, 240, -1};
    static const char* const kCapNames[] = {"Game default (30 / 60)", "60 fps", "120 fps",
                                            "144 fps", "165 fps", "240 fps", "Uncapped"};
    static int cap_index = [] {
      const int saved = nhl::LoadFpsCap(nhl::kDefaultFpsCap);
      for (int i = 0; i < int(std::size(kCaps)); ++i) {
        if (kCaps[i] == saved) return i;
      }
      return 0;
    }();
    Row("Frame rate");
    if (ImGui::Combo("##fps", &cap_index, kCapNames, int(std::size(kCapNames)))) {
      nhl::SaveFpsCap(kCaps[cap_index]);
    }
    RestartTag();
    bool vsync_on = REXCVAR_GET(vsync);
    Row("V-Sync");
    if (ImGui::Checkbox("##vsync", &vsync_on)) {
      REXCVAR_SET(vsync, vsync_on);
      nhl::SaveVsync(vsync_on);
    }
    RestartTag();
  }

  rinkside::Section("DISPLAY", g_menu_semibold);
  if (set_display_mode_ && display_mode_) {
    int mode = display_mode_();
    const char* kModes[] = {"Windowed", "Borderless", "Fullscreen"};
    Row("Display");
    if (ImGui::Combo("##display", &mode, kModes, IM_ARRAYSIZE(kModes))) {
      set_display_mode_(mode);  // live; persists internally
    }
    if (mode == nhl::kBorderless) {
      ImGui::TextDisabled("A window covering the screen: alt-tab and overlays stay smooth.");
    } else if (mode == nhl::kExclusiveFullscreen) {
      ImGui::TextDisabled("Exclusive while in front: the lowest latency; minimizes on alt-tab. Borderless if the driver refuses.");
    }
  }
  {
    struct Size { int w, h; const char* name; };
    static const Size kSizes[] = {{1280, 720, "720p (1280 x 720)"},
                                  {1920, 1080, "1080p (1920 x 1080)"},
                                  {2560, 1440, "1440p (2560 x 1440)"}};
    const int cur_w = nhl::LoadWindowWidth(1920), cur_h = nhl::LoadWindowHeight(1080);
    const char* preview = "Custom";
    for (const Size& sz : kSizes) {
      if (sz.w == cur_w && sz.h == cur_h) {
        preview = sz.name;
        break;
      }
    }
    Row("Render resolution");
    if (ImGui::BeginCombo("##size", preview)) {
      for (const Size& sz : kSizes) {
        if (ImGui::Selectable(sz.name, sz.w == cur_w && sz.h == cur_h)) {
          nhl::SaveWindowSize(sz.w, sz.h);
          if (set_window_size_) set_window_size_(sz.w, sz.h);
        }
      }
      ImGui::EndCombo();
    }
    if (display_mode_ && display_mode_() != nhl::kWindowed) {
      ImGui::TextDisabled("Fullscreen uses your display's resolution.");
    }
  }

  rinkside::Section("SUPERSAMPLING", g_menu_semibold);
  {
    // Supersampling, capped at 2x (nhl_settings.h).
    int render = REXCVAR_GET(draw_resolution_scale_x) >= 2 ? 1 : 0;
    static const char* const kRenders[] = {"Off (native rendering)",
                                           "2x (sharper, needs a stronger GPU)"};
    Row("Internal render scale");
    if (ImGui::Combo("##render", &render, kRenders, IM_ARRAYSIZE(kRenders))) {
      REXCVAR_SET(draw_resolution_scale_x, render + 1);
      REXCVAR_SET(draw_resolution_scale_y, render + 1);
      nhl::SaveSupersampling(render + 1);
    }
    RestartTag();
  }
#if defined(REX_HAS_FIDELITYFX_SDK)
  {
    static const char* const kEffects[] = {"bilinear", "fsr", "cas"};
    static const char* const kEffectNames[] = {"Off (plain scaling)", "AMD FSR 1 (sharper upscale)",
                                               "AMD CAS (sharpen only)"};
    const std::string cur = REXCVAR_GET(present_effect);
    int idx = -1;
    for (int i = 0; i < IM_ARRAYSIZE(kEffects); ++i) {
      if (cur == kEffects[i]) idx = i;
    }
    Row("Upscaling");
    if (ImGui::BeginCombo("##upscale", idx >= 0 ? kEffectNames[idx] : cur.c_str())) {
      for (int i = 0; i < IM_ARRAYSIZE(kEffects); ++i) {
        if (ImGui::Selectable(kEffectNames[i], i == idx)) {
          REXCVAR_SET(present_effect, std::string(kEffects[i]));
          nhl::SaveFfxEffect(kEffects[i]);
        }
      }
      ImGui::EndCombo();
    }
    RestartTag();
  }
#endif
  {
    static const char* const kAniso[] = {"Off", "1x", "2x", "4x", "8x", "16x (sharpest)"};
    int aniso = REXCVAR_GET(anisotropic_override);
    if (aniso < 0 || aniso > 5) aniso = 5;
    Row("Texture filtering");
    if (ImGui::Combo("##aniso", &aniso, kAniso, IM_ARRAYSIZE(kAniso))) {
      REXCVAR_SET(anisotropic_override, aniso);  // live
      nhl::SaveAnisotropic(aniso);
    }
  }
  {
    static const char* const kAa[] = {"Off", "FXAA (smoother edges, softer HUD text)"};
    int aa = nhl::LoadFxaa(/*fallback=*/false) ? 1 : 0;
    Row("Anti-aliasing");
    if (ImGui::Combo("##aa", &aa, kAa, IM_ARRAYSIZE(kAa))) nhl::SaveFxaa(aa == 1);
    RestartTag();
  }
  {
    bool soften = REXCVAR_GET(shadow_filter_linear);
    Row("Soft shadows");
    if (ImGui::Checkbox("##shadows", &soften)) {
      REXCVAR_SET(shadow_filter_linear, soften);  // live
      nhl::SaveShadowFilterLinear(soften);
    }
  }
  ImGui::Spacing();
  ImGui::TextDisabled("Display mode and render resolution apply immediately. Settings marked restart apply next launch.");
}

// A friend's game invite (src/online), on screen while the menu is closed: A or
// Enter accepts, B or Esc declines (the menu's Friends tab answers it too). The
// game gets no controller input while it shows, nor until the answering button is
// let go (it would act on that press too).
bool NhlEnhancementsDialog::DrawInvitePrompt(ImGuiIO& io, const PadState& pad) {
  static bool answered = false;   // waiting for the buttons to be let go
  static uint16_t prev = 0xFFFF;  // a button held when the invite arrives doesn't answer it
  std::string from;
  const bool pending = nhl::online::Enabled() && nhl::online::PendingInvite(&from);
  if (!pending && !answered) {
    prev = 0xFFFF;
    return false;
  }
  const uint16_t pressed = pad.buttons & ~prev;
  prev = pad.buttons;
  if (answered) {
    if (!(pad.buttons & (kPadA | kPadB))) answered = false;
    return true;
  }
  const bool accept = (pressed & kPadA) || ImGui::IsKeyPressed(ImGuiKey_Enter, false);
  const bool decline = (pressed & kPadB) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  if (accept || decline) {
    nhl::online::AnswerInvite(accept);
    answered = true;
    return true;
  }
  ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.82f), ImGuiCond_Always,
                          ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowBgAlpha(0.92f);
  ImGui::Begin("##nhl_invite", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                   ImGuiWindowFlags_NoNav);
  ImGui::SetWindowFontScale(1.6f);
  ImGui::Text("%s invited you to play", from.c_str());
  ImGui::SetWindowFontScale(1.3f);
  ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.35f, 1), "(A / Enter) Accept");
  ImGui::SameLine(0, 40);
  ImGui::TextColored(ImVec4(0.95f, 0.40f, 0.35f, 1), "(B / Esc) Decline");
  ImGui::End();
  return true;
}

// "Invite Friends" in the Online Team Play and Versus lobbies (src/online stands in
// for the Guide's friends list): the friends, online first; Up / Down (D-pad, left
// stick or arrow keys, held to repeat) choose, LB / RB page, A / Enter invites,
// B / Esc closes. The game gets no controller input while it shows, nor until the
// closing button is let go (B would leave the lobby).
bool NhlEnhancementsDialog::DrawInvitePicker(ImGuiIO& io, const PadState& pad) {
  static bool closing = false;    // waiting for the buttons to be let go
  static uint16_t prev = 0xFFFF;  // a button held when it opens does nothing
  static int selected = 0, first = 0;
  static int held_dir = 0;        // -1 up, +1 down while a direction is held
  static double next_repeat = 0;  // ImGui time of that direction's next step
  if (!closing && !nhl::online::InvitePickerOpen()) {
    prev = 0xFFFF;
    selected = first = held_dir = 0;
    return false;
  }
  const uint16_t pressed = pad.buttons & ~prev;
  prev = pad.buttons;
  if (closing) {
    if (!(pad.buttons & (kPadA | kPadB))) closing = false;
    return true;
  }
  if ((pressed & kPadB) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    nhl::online::CloseInvitePicker();
    closing = true;
    return true;
  }
  std::vector<nhl::online::InviteFriend> friends;
  const bool loaded = nhl::online::InvitePickerFriends(&friends);
  const int count = int(friends.size());

  // One step on a press, then repeating while held (as the game's menus do).
  const int dir = (pad.buttons & kPadDpadDown) || pad.ly < -0.5f ? 1
                  : (pad.buttons & kPadDpadUp) || pad.ly > 0.5f  ? -1
                                                                 : 0;
  const double now = ImGui::GetTime();
  int step = 0;
  if (dir != held_dir) {
    held_dir = dir;
    step = dir;
    next_repeat = now + 0.4;
  } else if (dir && now >= next_repeat) {
    step = dir;
    next_repeat = now + 0.08;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) step = 1;
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) step = -1;
  if ((pressed & kPadRShoulder) || ImGui::IsKeyPressed(ImGuiKey_PageDown)) step = kInviteRows;
  if ((pressed & kPadLShoulder) || ImGui::IsKeyPressed(ImGuiKey_PageUp)) step = -kInviteRows;
  selected = std::clamp(selected + step, 0, std::max(count - 1, 0));
  // The view moves only when the choice leaves it.
  if (selected < first) first = selected;
  if (selected >= first + kInviteRows) first = selected - kInviteRows + 1;
  first = std::clamp(first, 0, std::max(count - kInviteRows, 0));

  if (((pressed & kPadA) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) && selected < count &&
      friends[selected].online)
    nhl::online::InviteToGame(friends[selected].xuid);

  DrawGamePopupList(io, friends, loaded, selected, first);
  return true;
}

// The invite list as a game-style popup, centred: the screen dimmed, a black box
// with a thin light border, a title and hint over a divider, the friends (the
// chosen one on a light bar behind the green A button, its invite on the right,
// a scroll bar when they don't all fit) and the button hints under a second
// divider. Sized on a 720-line frame.
void NhlEnhancementsDialog::DrawGamePopupList(ImGuiIO& io,
                                              const std::vector<nhl::online::InviteFriend>& friends,
                                              bool loaded, int selected, int first) {
  const float s = io.DisplaySize.y / 720.0f;
  ImDrawList* dl = ImGui::GetForegroundDrawList();
  ImFont* bold = g_menu_semibold ? g_menu_semibold : ImGui::GetFont();
  ImFont* font = g_menu_font ? g_menu_font : bold;
  const float text = 18.0f * s, note = 15.0f * s, row = 34.0f * s, pad = 28.0f * s;
  const ImU32 white = IM_COL32(255, 255, 255, 255), grey = IM_COL32(140, 146, 152, 255);
  const ImU32 rule = IM_COL32(255, 255, 255, 40);

  const int count = int(friends.size());
  const int shown = std::max(1, std::min(count, kInviteRows));
  const bool scrolls = count > kInviteRows;

  const float w = 500.0f * s, header = 74.0f * s, footer = 52.0f * s;
  const float h = header + 12.0f * s + shown * row + 12.0f * s + footer;
  const float x0 = (io.DisplaySize.x - w) * 0.5f, y0 = (io.DisplaySize.y - h) * 0.5f;
  const float x1 = x0 + w, y1 = y0 + h;
  dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 140));
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(8, 10, 12, 245));
  dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(205, 205, 205, 255), 0.0f, 0, 1.5f * s);

  dl->AddText(bold, 22.0f * s, ImVec2(x0 + pad, y0 + 18.0f * s), white, "INVITE FRIENDS");
  dl->AddText(font, note, ImVec2(x0 + pad, y0 + 46.0f * s), grey, "Choose a friend to invite to your game session.");
  if (count > 1) {  // where the choice is in the list
    char where[32];
    std::snprintf(where, sizeof(where), "%d / %d", selected + 1, count);
    const float ww = font->CalcTextSizeA(note, FLT_MAX, 0.0f, where).x;
    dl->AddText(font, note, ImVec2(x1 - pad - ww, y0 + 22.0f * s), grey, where);
  }
  dl->AddLine(ImVec2(x0 + pad, y0 + header), ImVec2(x1 - pad, y0 + header), rule, 1.0f * s);

  // A face button as the game draws it: a coloured disc with the letter centred
  // on its glyph (not its line box, which sits it low).
  auto button = [&](ImVec2 c, ImU32 fill, char letter) {
    const float r = 10.0f * s, size = 14.0f * s;
    dl->AddCircleFilled(c, r, fill, 24);
    const char str[2] = {letter, 0};
    ImVec2 at(c.x - size * 0.3f, c.y - size * 0.5f);
    if (const ImFontGlyph* g = bold->GetFontBaked(size)->FindGlyph(ImWchar(letter)))
      at = ImVec2(c.x - (g->X0 + g->X1) * 0.5f, c.y - (g->Y0 + g->Y1) * 0.5f);
    dl->AddText(bold, size, at, white, str);
  };
  static const char* const kInvite[] = {"Online", "Sending invite...", "Invite sent", "Not in the game",
                                        "No answer"};
  const float list0 = y0 + header + 12.0f * s;
  float y = list0;
  const float bar0 = x0 + pad - 8.0f * s, bar1 = x1 - pad + 8.0f * s - (scrolls ? 14.0f * s : 0.0f);
  const float name_x = x0 + pad + 26.0f * s, status_x = bar1 - 8.0f * s;
  if (!loaded || friends.empty()) {
    const char* msg = !loaded ? "Loading friends..." : "No friends yet: add some in the F1 menu's Friends tab.";
    const float mw = font->CalcTextSizeA(text, FLT_MAX, 0.0f, msg).x;
    dl->AddText(font, text, ImVec2((x0 + x1 - mw) * 0.5f, y + (row - text) * 0.5f), grey, msg);
  }
  for (int i = first; i < count && i < first + kInviteRows; ++i, y += row) {
    const auto& f = friends[i];
    const bool on = i == selected;
    const float ty = y + (row - text) * 0.5f;
    if (on) {
      dl->AddRectFilledMultiColor(ImVec2(bar0, y + 2.0f * s), ImVec2(bar1, y + row - 2.0f * s),
                                  IM_COL32(238, 240, 242, 255), IM_COL32(238, 240, 242, 255),
                                  IM_COL32(196, 200, 204, 255), IM_COL32(196, 200, 204, 255));
      button(ImVec2(x0 + pad + 8.0f * s, y + row * 0.5f), IM_COL32(96, 168, 48, 255), 'A');
    }
    const ImU32 ink = on ? IM_COL32(16, 16, 16, 255) : f.online ? white : grey;
    dl->AddText(bold, text, ImVec2(name_x, ty), ink, f.name.c_str());
    const char* status = f.online ? kInvite[std::clamp(f.invite, 0, 4)] : "Offline";
    const ImU32 status_ink = f.online && f.invite == 2 ? (on ? IM_COL32(40, 120, 20, 255)
                                                             : IM_COL32(120, 200, 80, 255))
                                                       : on ? IM_COL32(70, 74, 78, 255) : grey;
    const float sw = font->CalcTextSizeA(note, FLT_MAX, 0.0f, status).x;
    dl->AddText(font, note, ImVec2(status_x - sw, y + (row - note) * 0.5f), status_ink, status);
  }
  if (scrolls) {  // a thin rail with a thumb the size of the visible share
    const float rx = x1 - pad + 4.0f * s, top = list0 + 2.0f * s, bottom = list0 + shown * row - 2.0f * s;
    const float span = bottom - top;
    const float thumb = std::max(span * kInviteRows / count, 16.0f * s);
    const float t = top + (span - thumb) * first / float(count - kInviteRows);
    dl->AddRectFilled(ImVec2(rx - 1.5f * s, top), ImVec2(rx + 1.5f * s, bottom), IM_COL32(255, 255, 255, 30),
                      2.0f * s);
    dl->AddRectFilled(ImVec2(rx - 2.5f * s, t), ImVec2(rx + 2.5f * s, t + thumb), IM_COL32(205, 205, 205, 220),
                      3.0f * s);
  }

  // The button hints, centred under a divider.
  const float fy = y1 - footer;
  dl->AddLine(ImVec2(x0 + pad, fy), ImVec2(x1 - pad, fy), rule, 1.0f * s);
  const float invite_w = font->CalcTextSizeA(text, FLT_MAX, 0.0f, "Invite").x;
  const float close_w = font->CalcTextSizeA(text, FLT_MAX, 0.0f, "Close").x;
  const float gap = 30.0f * s, icon = 26.0f * s;
  float hx = (x0 + x1 - (icon + invite_w + gap + icon + close_w)) * 0.5f;
  const float hy = fy + footer * 0.5f;
  button(ImVec2(hx + 10.0f * s, hy), IM_COL32(96, 168, 48, 255), 'A');
  dl->AddText(font, text, ImVec2(hx + icon, hy - text * 0.5f), white, "Invite");
  hx += icon + invite_w + gap;
  button(ImVec2(hx + 10.0f * s, hy), IM_COL32(200, 40, 30, 255), 'B');
  dl->AddText(font, text, ImVec2(hx + icon, hy - text * 0.5f), white, "Close");
}

void NhlEnhancementsDialog::DrawFriendsTab() {
  std::string inviter;
  if (nhl::online::Enabled() && nhl::online::PendingInvite(&inviter)) {
    rinkside::Section("GAME INVITE", g_menu_semibold);
    ImGui::TextWrapped("%s invited you to play.", inviter.c_str());
    if (ImGui::Button("Accept")) nhl::online::AnswerInvite(true);
    ImGui::SameLine();
    if (ImGui::Button("Decline")) nhl::online::AnswerInvite(false);
    ImGui::Spacing();
  }
  if (!nhl::account::Available()) {
    rinkside::Section("FRIENDS", g_menu_semibold);
    ImGui::TextWrapped("Sign in to the RinkSide launcher and start the game from it to see your "
                       "friends here.");
    return;
  }
  // Keep presence fresh while the tab is open.
  if (ImGui::GetTime() - friends_polled_at_ > 15.0) {
    nhl::account::RefreshFriends();
    friends_polled_at_ = ImGui::GetTime();
  }
  const nhl::account::Friends f = nhl::account::GetFriends();
  const std::string error = nhl::account::LastError();
  if (!error.empty()) ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.42f, 1), "%s", error.c_str());
  if (const std::string action = nhl::account::LastAction(); !action.empty()) {
    ImGui::TextDisabled("%s", action.c_str());
  }

  if (!f.incoming.empty()) {
    rinkside::Section("FRIEND REQUESTS", g_menu_semibold);
    for (const std::string& name : f.incoming) {
      ImGui::PushID(name.c_str());
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(name.c_str());
      ImGui::SameLine(U(260));
      if (ImGui::SmallButton("Accept")) nhl::account::AddFriend(name);
      ImGui::SameLine();
      if (ImGui::SmallButton("Decline")) nhl::account::RemoveFriend(name);
      ImGui::PopID();
    }
  }

  rinkside::Section("FRIENDS", g_menu_semibold);
  if (!f.loaded) {
    ImGui::TextDisabled("Loading...");
  } else if (f.friends.empty()) {
    ImGui::TextDisabled("No friends yet: add one by username below.");
  } else {
    int online = 0;
    for (const auto& fr : f.friends) online += fr.online;
    ImGui::TextDisabled("%d online", online);
    for (const auto& fr : f.friends) {
      ImGui::PushID(fr.username.c_str());
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(fr.online ? ImVec4(0.35f, 0.84f, 0.55f, 1) : ImVec4(0.45f, 0.5f, 0.56f, 1),
                         fr.online ? "\xE2\x97\x8F" : "\xE2\x97\x8B");
      ImGui::SameLine();
      ImGui::TextUnformatted(fr.username.c_str());
      ImGui::SameLine(U(260));
      ImGui::TextDisabled("%s", !fr.status.empty() ? fr.status.c_str() : fr.online ? "In game" : "Offline");
      ImGui::SameLine(U(460));
      if (ImGui::SmallButton("Remove")) nhl::account::RemoveFriend(fr.username);
      ImGui::PopID();
    }
  }
  if (!f.outgoing.empty()) {
    ImGui::Spacing();
    ImGui::TextDisabled("Waiting for: ");
    for (const std::string& name : f.outgoing) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s", name.c_str());
    }
  }

  // Everyone active on RinkSide and what they're doing (queueing for which mode, playing,
  // in the menus or only the launcher open); Add sends a friend request.
  rinkside::Section("PLAYERS ONLINE", g_menu_semibold);
  if (!f.loaded) {
    ImGui::TextDisabled("Loading...");
  } else if (f.online.empty()) {
    ImGui::TextDisabled("Nobody else is online right now.");
  } else {
    ImGui::TextDisabled("%d online", static_cast<int>(f.online.size()));
    const std::string me = nhl::account::Username();
    const auto same = [](const std::string& a, const std::string& b) {
      return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
             });
    };
    for (const auto& p : f.online) {
      ImGui::PushID(("online:" + p.username).c_str());
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(ImVec4(0.35f, 0.84f, 0.55f, 1), "\xE2\x97\x8F");
      ImGui::SameLine();
      ImGui::TextUnformatted(p.username.c_str());
      ImGui::SameLine(U(260));
      ImGui::TextDisabled("%s", p.status.c_str());
      const bool known = same(p.username, me) ||
                         std::any_of(f.friends.begin(), f.friends.end(),
                                     [&](const auto& fr) { return same(fr.username, p.username); }) ||
                         std::any_of(f.outgoing.begin(), f.outgoing.end(),
                                     [&](const auto& n) { return same(n, p.username); });
      if (!known) {
        ImGui::SameLine(U(460));
        if (ImGui::SmallButton("Add")) nhl::account::AddFriend(p.username);
      }
      ImGui::PopID();
    }
  }

  rinkside::Section("ADD A FRIEND", g_menu_semibold);
  ImGui::SetNextItemWidth(U(260));
  const bool enter = ImGui::InputTextWithHint("##add_friend", "Username", add_friend_,
                                              sizeof(add_friend_),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  if ((ImGui::Button("Send request") || enter) && add_friend_[0]) {
    nhl::account::AddFriend(add_friend_);
    add_friend_[0] = 0;
  }
  ImGui::Spacing();
  ImGui::TextWrapped("To play a friend: Online Versus, Play a Friend, then invite them from the "
                     "team screen. For incoming game invites, press F1, open Friends, and click Accept.");
}

void NhlEnhancementsDialog::DrawProfileTab() {
  if (!nhl::account::Available()) {
    rinkside::Section("PROFILE", g_menu_semibold);
    ImGui::TextWrapped("Sign in to the RinkSide launcher and start the game from it to see your "
                       "rank and record here.");
    return;
  }
  const nhl::account::Profile pr = nhl::account::GetProfile();
  if (!pr.loaded) {
    const std::string error = nhl::account::LastError();
    ImGui::TextDisabled("%s", error.empty() ? "Loading your profile..." : error.c_str());
    return;
  }
  const bool placed = !pr.rank.empty() && pr.rank != "Unranked";
  rinkside::Section("PLAYER", g_menu_semibold);
  ImGui::SetWindowFontScale(1.6f);
  ImGui::TextUnformatted(pr.username.c_str());
  ImGui::SetWindowFontScale(1.0f);
  ImGui::SameLine(U(330));
  ImGui::BeginGroup();
  ImGui::TextDisabled("ELO RATING");
  ImGui::SetWindowFontScale(1.6f);
  ImGui::Text("%d", pr.rating);
  ImGui::SetWindowFontScale(1.0f);
  if (placed) {
    ImGui::TextColored(rinkside::EloRankColor(pr.rating), "%s", pr.rank.c_str());
  } else {
    ImGui::TextDisabled("Placement %d/%d", pr.placement_played, pr.placement_required);
  }
  ImGui::EndGroup();
  ImGui::SameLine(U(520));
  ImGui::BeginGroup();
  ImGui::TextDisabled("RECORD");
  ImGui::Text("%d-%d-%d", pr.wins, pr.losses, pr.draws);
  ImGui::TextDisabled("%d games, %d-%d goals", pr.games, pr.goals_for, pr.goals_against);
  ImGui::EndGroup();

  rinkside::Section("RECENT GAMES", g_menu_semibold);
  if (pr.recent.empty()) {
    ImGui::TextDisabled("No recent matches yet.");
  } else if (ImGui::BeginTable("##recent", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                                  ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("MATCH", ImGuiTableColumnFlags_WidthStretch, 2.5f);
    ImGui::TableSetupColumn("SCORE", ImGuiTableColumnFlags_WidthFixed, U(90));
    ImGui::TableSetupColumn("RESULT", ImGuiTableColumnFlags_WidthFixed, U(80));
    ImGui::TableSetupColumn("ELO", ImGuiTableColumnFlags_WidthFixed, U(110));
    ImGui::TableHeadersRow();
    for (const auto& g : pr.recent) {
      const bool complete = g.confirmed && g.my_score >= 0 && g.their_score >= 0;
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::Text("vs %s", g.opponent.c_str());
      ImGui::TableSetColumnIndex(1);
      if (g.my_score >= 0 && g.their_score >= 0) {
        ImGui::Text("%d - %d", g.my_score, g.their_score);
      } else {
        ImGui::TextDisabled("-");
      }
      ImGui::TableSetColumnIndex(2);
      if (!complete) {
        ImGui::TextDisabled("-");
      } else if (g.my_score > g.their_score) {
        ImGui::TextColored(ImVec4(0.25f, 0.86f, 0.60f, 1), "WIN");
      } else if (g.my_score < g.their_score) {
        ImGui::TextColored(ImVec4(0.95f, 0.42f, 0.42f, 1), "LOSS");
      } else {
        ImGui::TextColored(ImVec4(0.82f, 0.77f, 0.45f, 1), "DRAW");
      }
      ImGui::TableSetColumnIndex(3);
      if (!g.ranked) {
        ImGui::TextDisabled("Unranked");
      } else if (!g.confirmed) {
        ImGui::TextDisabled("Pending");
      } else if (g.has_elo) {
        const ImVec4 color = g.elo_change > 0   ? ImVec4(0.25f, 0.86f, 0.60f, 1)
                             : g.elo_change < 0 ? ImVec4(0.95f, 0.42f, 0.42f, 1)
                                                : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        ImGui::TextColored(color, "%.0f  %+.0f", g.elo_after, g.elo_change);
      } else {
        ImGui::TextDisabled("-");
      }
    }
    ImGui::EndTable();
  }
  ImGui::Spacing();
  if (ImGui::Button("Refresh")) nhl::account::RefreshProfile();
}

// Developers only (NHL_DEV_OVERLAYS): color grade, engine tunables, RE tools.
void NhlEnhancementsDialog::DrawDeveloperTab(bool friend_game) {
  if (ImGui::CollapsingHeader("Color grade")) {
    bool grade_on = REXCVAR_GET(present_grade_enable);
    if (ImGui::Checkbox("Enable color grade", &grade_on)) {
      REXCVAR_SET(present_grade_enable, grade_on);
      nhl::SaveGradeEnable(grade_on);
    }
    ImGui::BeginDisabled(!grade_on);
    auto grade_slider = [](const char* label, float lo, float hi, double (*getter)(),
                           void (*setter)(double), void (*saver)(double)) {
      float v = static_cast<float>(getter());
      if (ImGui::SliderFloat(label, &v, lo, hi, "%.2f")) {
        setter(double(v));
        saver(double(v));
      }
    };
    grade_slider("Exposure (EV)", -2.0f, 2.0f, [] { return REXCVAR_GET(present_grade_exposure); },
                 [](double v) { REXCVAR_SET(present_grade_exposure, v); }, &nhl::SaveGradeExposure);
    grade_slider("Contrast", 0.5f, 1.5f, [] { return REXCVAR_GET(present_grade_contrast); },
                 [](double v) { REXCVAR_SET(present_grade_contrast, v); }, &nhl::SaveGradeContrast);
    grade_slider("Saturation", 0.0f, 2.0f, [] { return REXCVAR_GET(present_grade_saturation); },
                 [](double v) { REXCVAR_SET(present_grade_saturation, v); },
                 &nhl::SaveGradeSaturation);
    grade_slider("Brightness", -0.25f, 0.25f, [] { return REXCVAR_GET(present_grade_brightness); },
                 [](double v) { REXCVAR_SET(present_grade_brightness, v); },
                 &nhl::SaveGradeBrightness);
    grade_slider("Temperature (warm+)", -1.0f, 1.0f,
                 [] { return REXCVAR_GET(present_grade_temperature); },
                 [](double v) { REXCVAR_SET(present_grade_temperature, v); },
                 &nhl::SaveGradeTemperature);
    grade_slider("Tint (green+)", -1.0f, 1.0f, [] { return REXCVAR_GET(present_grade_tint); },
                 [](double v) { REXCVAR_SET(present_grade_tint, v); }, &nhl::SaveGradeTint);
    grade_slider("Filmic tone-map", 0.0f, 1.0f, [] { return REXCVAR_GET(present_grade_tonemap); },
                 [](double v) { REXCVAR_SET(present_grade_tonemap, v); }, &nhl::SaveGradeTonemap);
    ImGui::EndDisabled();
  }
  if (ImGui::CollapsingHeader("Shadows (advanced)")) {
    int softness = std::clamp(int(REXCVAR_GET(shadow_softness)), 0, 4);
    if (ImGui::SliderInt("Shadow softness", &softness, 0, 4, softness == 0 ? "off" : "%d")) {
      REXCVAR_SET(shadow_softness, softness);
      nhl::SaveShadowSoftness(softness);
    }
  }
  if (friend_game) {
    DrawTunables();
    DrawDevTools();
  } else {
    ImGui::TextDisabled("Engine Tunables and Developer Tools: in games against a friend.");
  }
}

void NhlEnhancementsDialog::DrawFooter() {
  ImGui::Separator();
  if (ImGui::Button("Resume", ImVec2(U(140), 0))) {
    visible_ = false;
    confirm_exit_ = false;
    nhl::g_block_guest_input.store(false, std::memory_order_relaxed);
  }
  ImGui::SameLine();
  if (!confirm_exit_) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.15f, 0.15f, 1.0f));
    if (ImGui::Button("Quit game", ImVec2(U(140), 0))) confirm_exit_ = true;
    ImGui::PopStyleColor();
  } else {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Quit to desktop?");
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.1f, 0.1f, 1.0f));
    if (ImGui::Button("Quit") && on_exit_) {
      nhl::g_block_guest_input.store(false, std::memory_order_relaxed);
      on_exit_();
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) confirm_exit_ = false;
  }
}

namespace {
// A dimmed "(?)" that shows `text` on hover. Used by the curated panels.
void HelpMarker(const char* text) {
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
}

// Sort a tunable-tree node's children by segment (and recurse) so the browser
// renders categories alphabetically.
void SortTunNode(TunTreeNode& n) {
  std::sort(n.children.begin(), n.children.end(),
            [](const TunTreeNode& a, const TunTreeNode& b) { return a.seg < b.seg; });
  for (TunTreeNode& c : n.children) SortTunNode(c);
}

// Case-insensitive substring test (needle assumed already lowercased).
bool ContainsCi(const char* hay, const char* needle_lower) {
  if (!needle_lower[0]) return true;
  for (; *hay; ++hay) {
    const char* h = hay;
    const char* n = needle_lower;
    while (*h && *n &&
           static_cast<char>(std::tolower(static_cast<unsigned char>(*h))) == *n) {
      ++h;
      ++n;
    }
    if (!*n) return true;
  }
  return false;
}
}  // namespace

void NhlEnhancementsDialog::RefreshTunableFilter() {
  tun_filtered_.clear();
  if (!tunables_) return;
  char needle[sizeof(tun_filter_)];
  for (size_t i = 0; i < sizeof(needle); ++i)
    needle[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(tun_filter_[i])));
  const size_t count = tunables_->Count();
  for (size_t i = 0; i < count; ++i) {
    const TunableEntry e = tunables_->Info(i);
    if (tun_only_overridden_ && !tunables_->IsOverridden(i)) continue;
    // Match the gXxx name OR the human label (so a search for "injury" finds
    // both gInjury* and "Injury Occurrence Level").
    if (!ContainsCi(e.name, needle) && !(e.label[0] && ContainsCi(e.label, needle)))
      continue;
    tun_filtered_.push_back(static_cast<int>(i));
  }
  RebuildTunableTree();
}

void NhlEnhancementsDialog::EnsureTunableIndex() {
  if (tun_index_built_ || !tunables_) return;
  const size_t count = tunables_->Count();
  tun_by_name_.reserve(count * 2);
  for (size_t i = 0; i < count; ++i)
    tun_by_name_.emplace(tunables_->Info(i).name, static_cast<int>(i));
  tun_index_built_ = true;
}

int NhlEnhancementsDialog::FindTunable(const char* name) const {
  auto it = tun_by_name_.find(name);
  return it == tun_by_name_.end() ? -1 : it->second;
}

void NhlEnhancementsDialog::DrawTunables() {
  if (!tunables_) return;
  if (!ImGui::CollapsingHeader("Engine Tunables")) return;

  using State = ITunableStore::State;
  const State st = tunables_->GetState();
  if (st == State::kUnavailable) {
    ImGui::TextDisabled("No guest memory to scan on this path.");
    return;
  }
  if (st == State::kIdle) {
    ImGui::TextWrapped(
        "Live editor for the engine's 12,000+ gXxx constants (physics, AI, "
        "animation, rules). Friendly panels below; full list under Advanced. "
        "Building the index scans guest memory once.");
    if (ImGui::Button("Build tunable index")) tunables_->RequestBuild();
    return;
  }
  if (st == State::kBuilding) {
    ImGui::TextDisabled("Building tunable index\xE2\x80\xA6 (one-time scan)");
    return;
  }

  // Ready.
  EnsureTunableIndex();
  EnsureSchemaLoaded();
  ImGui::TextDisabled("%zu tunables, %zu overridden", tunables_->Count(),
                      tunables_->OverrideCount());
  if (ImGui::Button("Save")) tunables_->Save();
  ImGui::SameLine();
  if (ImGui::Button("Revert all")) {
    tunables_->ClearAll();
    tun_dirty_filter_ = true;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("(saved values apply in every game against a friend)");

  // Schema-driven friendly panels (primary view).
  if (schema_state_ == 1) {
    DrawSchemaPanels();
  } else {
    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                       "tunables_schema.tsv not found next to the exe \xE2\x80\x94 "
                       "raw list only.");
  }

  // The full raw browser (every gXxx by category) stays as a fallback.
  if (ImGui::CollapsingHeader("Advanced \xE2\x80\x94 raw list")) {
    DrawTunableAdvanced();
  }
}

// --- Schema-driven panels -------------------------------------------------

void NhlEnhancementsDialog::EnsureSchemaLoaded() {
  if (schema_state_ != 0) return;
  const std::filesystem::path path =
      rex::filesystem::GetExecutableFolder() / "tunables_schema.tsv";
  std::ifstream f(path);
  if (!f) {
    schema_state_ = 2;  // missing
    return;
  }
  auto to_f = [](const std::string& s, bool& has) -> float {
    if (s.empty()) { has = false; return 0.0f; }
    has = true;
    return std::strtof(s.c_str(), nullptr);
  };
  std::string line;
  while (std::getline(f, line)) {
    if (line.empty()) continue;
    // Split into 11 tab-separated fields.
    std::string col[11];
    size_t start = 0;
    int n = 0;
    for (; n < 11; ++n) {
      const size_t tab = line.find('\t', start);
      if (tab == std::string::npos || n == 10) {
        col[n] = line.substr(start);
        ++n;
        break;
      }
      col[n] = line.substr(start, tab - start);
      start = tab + 1;
    }
    if (n < 6 || col[0].empty()) continue;  // need at least name..widget
    SchemaEntry e;
    e.name = col[0];
    // col[1] = panel, col[2] = section
    e.section = col[2];
    e.label = col[3].empty() ? col[0] : col[3];
    e.type = col[4].empty() ? 'f' : col[4][0];
    e.widget = col[5].empty() ? 't' : col[5][0];
    e.vmin = to_f(col[6], e.has_min);
    e.vmax = to_f(col[7], e.has_max);
    e.vstep = to_f(col[8], e.has_step);
    e.unit = col[9];
    e.help = col[10];
    e.store_idx = FindTunable(e.name.c_str());

    const int sidx = static_cast<int>(schema_.size());
    schema_.push_back(std::move(e));
    // Group into panels (first-seen order).
    const std::string& panel = col[1].empty() ? std::string("Misc") : col[1];
    SchemaPanel* p = nullptr;
    for (SchemaPanel& cand : panels_)
      if (cand.name == panel) { p = &cand; break; }
    if (!p) {
      panels_.push_back(SchemaPanel{panel, {}});
      p = &panels_.back();
    }
    p->entries.push_back(sidx);
  }
  // Sort panels alphabetically, "Misc" last; entries within a panel by section.
  std::sort(panels_.begin(), panels_.end(),
            [](const SchemaPanel& a, const SchemaPanel& b) {
              if ((a.name == "Misc") != (b.name == "Misc"))
                return b.name == "Misc";
              return a.name < b.name;
            });
  for (SchemaPanel& p : panels_)
    std::sort(p.entries.begin(), p.entries.end(), [this](int a, int b) {
      if (schema_[a].section != schema_[b].section)
        return schema_[a].section < schema_[b].section;
      return schema_[a].label < schema_[b].label;
    });
  schema_state_ = 1;
}

void NhlEnhancementsDialog::DrawSchemaRow(const SchemaEntry& e) {
  if (e.store_idx < 0) {
    ImGui::TextDisabled("%s \xE2\x80\x94 (n/a)", e.label.c_str());
    return;
  }
  const size_t idx = static_cast<size_t>(e.store_idx);
  const uint32_t bits = tunables_->Get(idx);
  const bool over = tunables_->IsOverridden(idx);

  ImGui::PushID(e.name.c_str());
  ImGui::SetNextItemWidth(U(180.0));
  bool changed = false;
  uint32_t new_bits = bits;
  if (e.widget == 'c' || e.type == 'b') {
    bool b = bits != 0;
    if (ImGui::Checkbox("##v", &b)) { new_bits = b ? 1u : 0u; changed = true; }
  } else if (e.type == 'i') {
    int v = static_cast<int>(bits);
    const bool sl = e.widget == 's' && e.has_min && e.has_max;
    if (sl ? ImGui::SliderInt("##v", &v, static_cast<int>(e.vmin),
                              static_cast<int>(e.vmax))
           : ImGui::InputInt("##v", &v, 1, 10)) {
      if (sl) v = v < e.vmin ? static_cast<int>(e.vmin)
                             : (v > e.vmax ? static_cast<int>(e.vmax) : v);
      new_bits = static_cast<uint32_t>(v);
      changed = true;
    }
  } else {  // float
    float v;
    std::memcpy(&v, &bits, 4);
    const bool sl = e.widget == 's' && e.has_min && e.has_max;
    if (sl ? ImGui::SliderFloat("##v", &v, e.vmin, e.vmax, "%.3f")
           : ImGui::InputFloat("##v", &v, 0.0f, 0.0f, "%.4f",
                               ImGuiInputTextFlags_EnterReturnsTrue)) {
      std::memcpy(&new_bits, &v, 4);
      changed = true;
    }
  }
  if (changed) tunables_->Set(idx, new_bits);

  ImGui::SameLine();
  if (over) {
    if (ImGui::SmallButton("\xE2\x86\xBA")) tunables_->Reset(idx);
    ImGui::SameLine();
  }
  // Label (+ unit), orange when overridden.
  const char* lbl = e.label.c_str();
  if (over)
    ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.25f, 1.0f), "%s", lbl);
  else
    ImGui::TextUnformatted(lbl);
  if (!e.unit.empty()) {
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", e.unit.c_str());
  }
  if (!e.help.empty()) HelpMarker(e.help.c_str());
  ImGui::PopID();
}

void NhlEnhancementsDialog::DrawSchemaPanels() {
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::InputTextWithHint("##schema_filter", "search all settings (name or label)",
                           schema_filter_, sizeof(schema_filter_));
  char needle[sizeof(schema_filter_)];
  for (size_t i = 0; i < sizeof(needle); ++i)
    needle[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(schema_filter_[i])));
  const bool filtering = needle[0] != '\0';

  for (const SchemaPanel& p : panels_) {
    // Gather entries that pass the filter.
    int matches = 0;
    for (int si : p.entries) {
      const SchemaEntry& e = schema_[si];
      if (!filtering || ContainsCi(e.label.c_str(), needle) ||
          ContainsCi(e.name.c_str(), needle))
        ++matches;
    }
    if (matches == 0) continue;

    if (filtering) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    char header[128];
    std::snprintf(header, sizeof(header), "%s (%d)##panel_%s", p.name.c_str(),
                  matches, p.name.c_str());
    if (!ImGui::CollapsingHeader(header)) continue;

    ImGui::Indent();
    std::string cur_section = "\x01";  // sentinel so the first section emits
    for (int si : p.entries) {
      const SchemaEntry& e = schema_[si];
      if (filtering && !ContainsCi(e.label.c_str(), needle) &&
          !ContainsCi(e.name.c_str(), needle))
        continue;
      if (e.section != cur_section) {
        cur_section = e.section;
        if (!cur_section.empty()) ImGui::SeparatorText(cur_section.c_str());
      }
      DrawSchemaRow(e);
    }
    ImGui::Unindent();
  }
}

// --- Advanced raw browser (nested category tree) --------------------------

void NhlEnhancementsDialog::RebuildTunableTree() {
  tun_tree_root_ = TunTreeNode{};
  if (!tunables_) return;
  for (int idx : tun_filtered_) {
    const TunableEntry e = tunables_->Info(static_cast<size_t>(idx));
    TunTreeNode* node = &tun_tree_root_;
    const char* s = e.group;
    while (*s) {
      const char* slash = std::strchr(s, '/');
      const std::string seg = slash ? std::string(s, slash - s) : std::string(s);
      TunTreeNode* child = nullptr;
      for (TunTreeNode& c : node->children)
        if (c.seg == seg) { child = &c; break; }
      if (!child) {
        node->children.push_back(TunTreeNode{seg, {}, {}});
        child = &node->children.back();
      }
      node = child;
      if (!slash) break;
      s = slash + 1;
    }
    node->leaves.push_back(idx);
  }
  SortTunNode(tun_tree_root_);
}

void NhlEnhancementsDialog::RenderTunableTreeNode(const TunTreeNode& node) {
  for (const TunTreeNode& c : node.children) {
    if (ImGui::TreeNode(c.seg.c_str())) {
      RenderTunableTreeNode(c);
      ImGui::TreePop();
    }
  }
  for (int idx : node.leaves) RenderTunableRow(idx);
}

void NhlEnhancementsDialog::RenderTunableRow(int idx) {
  const TunableEntry e = tunables_->Info(static_cast<size_t>(idx));
  const uint32_t bits = tunables_->Get(static_cast<size_t>(idx));
  const bool over = tunables_->IsOverridden(static_cast<size_t>(idx));

  ImGui::PushID(idx);
  ImGui::SetNextItemWidth(U(150.0));
  bool changed = false;
  uint32_t new_bits = bits;
  if (tun_hex_) {
    int hv = static_cast<int>(bits);
    if (ImGui::InputInt("##v", &hv, 0, 0,
                        ImGuiInputTextFlags_CharsHexadecimal |
                            ImGuiInputTextFlags_EnterReturnsTrue)) {
      new_bits = static_cast<uint32_t>(hv);
      changed = true;
    }
  } else if (e.type == TunableType::kBool) {
    bool b = bits != 0;
    if (ImGui::Checkbox("##v", &b)) {
      new_bits = b ? 1u : 0u;
      changed = true;
    }
  } else if (e.type == TunableType::kInt) {
    int iv = static_cast<int>(bits);
    if (ImGui::InputInt("##v", &iv, 1, 10,
                        ImGuiInputTextFlags_EnterReturnsTrue)) {
      new_bits = static_cast<uint32_t>(iv);
      changed = true;
    }
  } else {  // float (and unknown — edited as float)
    float fv;
    std::memcpy(&fv, &bits, 4);
    if (ImGui::InputFloat("##v", &fv, 0.0f, 0.0f, "%.4f",
                          ImGuiInputTextFlags_EnterReturnsTrue)) {
      std::memcpy(&new_bits, &fv, 4);
      changed = true;
    }
  }
  if (changed) tunables_->Set(static_cast<size_t>(idx), new_bits);

  ImGui::SameLine();
  if (over) {
    if (ImGui::SmallButton("\xE2\x86\xBA")) tunables_->Reset(static_cast<size_t>(idx));
    ImGui::SameLine();
  }
  // Prefer the human label as the row text; fall back to the gXxx name.
  const char* shown = e.label[0] ? e.label : e.name;
  if (over)
    ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.25f, 1.0f), "%s", shown);
  else
    ImGui::TextUnformatted(shown);
  if (ImGui::IsItemHovered()) {
    const char* tn = e.type == TunableType::kBool   ? "bool"
                     : e.type == TunableType::kInt   ? "int"
                     : e.type == TunableType::kFloat ? "float"
                                                     : "unknown";
    float cf;
    std::memcpy(&cf, &e.captured_bits, 4);
    ImGui::SetTooltip("%s\ngroup: %s\ntype: %s%s\nstock: %.4f (0x%08X)", e.name,
                      e.group, tn, e.scalar ? "" : " (non-scalar)", cf,
                      e.captured_bits);
  }
  ImGui::PopID();
}

void NhlEnhancementsDialog::DrawTunableAdvanced() {
  // Filters. Any change marks the filtered list + tree dirty.
  if (ImGui::InputTextWithHint("##tun_filter", "filter by name or label",
                               tun_filter_, sizeof(tun_filter_)))
    tun_dirty_filter_ = true;
  ImGui::Checkbox("Raw hex", &tun_hex_);
  ImGui::SameLine();
  if (ImGui::Checkbox("Only overridden", &tun_only_overridden_))
    tun_dirty_filter_ = true;

  // Rebuild the filtered index + tree when text/flags change.
  if (tun_dirty_filter_ || tun_last_filter_ != tun_filter_) {
    RefreshTunableFilter();  // also rebuilds the tree
    tun_last_filter_ = tun_filter_;
    tun_dirty_filter_ = false;
  }

  ImGui::TextDisabled("%zu shown", tun_filtered_.size());
  if (ImGui::BeginChild("##tun_tree", ImVec2(0, U(360)), true)) {
    RenderTunableTreeNode(tun_tree_root_);
  }
  ImGui::EndChild();
}

void NhlEnhancementsDialog::DrawDevTools() {
  if (!ImGui::CollapsingHeader("Developer Tools")) return;

  ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.2f, 1.0f),
                     "\xE2\x9A\xA0 RE diagnostics \xE2\x80\x94 for development.");

  // Stick-picker list scan. The create-player stick picker shows a fixed subset
  // of the on-disk sticks; the list isn't a static data array, so we scan live
  // guest memory for it. Must be run WHILE the stick picker is on-screen.
  ImGui::TextWrapped(
      "Scan stick list: open Create/Edit Player \xE2\x86\x92 the stick picker "
      "FIRST, then click. Walks guest memory for the picker's item list and "
      "writes stick_list_scan.txt next to the exe.");
  if (!dev_scan_stick_list_) {
    ImGui::TextDisabled("(unavailable on this path)");
    return;
  }
  if (ImGui::Button("Scan stick list")) {
    dev_scan_stick_list_();
    dev_stick_scan_fired_ = true;
  }
  if (dev_stick_scan_fired_) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.5f, 0.85f, 1.0f, 1.0f),
                       "scan dispatched \xE2\x86\x92 stick_list_scan.txt");
  }
}

}  // namespace nhl::ui
