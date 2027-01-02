#include "shared/renderer/core/aspect.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/match/goal_camera.h"
#include "shared/renderer/core/nhl_settings.h"

REX_EXTERN(__imp__sub_83433C88);
REX_EXTERN(__imp__sub_83669BA0);

namespace nhl::aspect {
namespace {

// Byte: in a match, from the end of its loading until it is left, with its cutscenes, replays and pause
// menu. What the game's render thread goes by (sub_82FEC148).
constexpr uint32_t kInMatch = 0x83BFE993;

constexpr float kNarrowest = 0.4f, kWidest = 3.7f;

std::atomic<bool> g_available{false};
std::atomic<float> g_window{kNative};
thread_local float t_ratio = 0;  // while views are built: their shape, 0 = the game's own

int Find(const std::string& key) {
  for (int i = 0; i < kChoiceCount; ++i)
    if (key == kChoices[i].key) return i;
  return -1;
}

std::atomic<int>& Index() {
  static std::atomic<int> index = [] {
    const char* env = std::getenv("NHL_ASPECT");
    int i = env && *env ? Find(env) : -1;
    if (env && *env && i < 0) REXLOG_WARN("[aspect] NHL_ASPECT={} is not a choice", env);
    if (i < 0) i = Find(nhl::LoadString("aspect_ratio", "auto"));
    return std::max(i, 0);
  }();
  return index;
}

std::atomic<bool>& Edges() {
  static std::atomic<bool> edges = [] {
    const char* env = std::getenv("NHL_HUD_EDGES");
    return env && *env ? *env == '1' : nhl::LoadBool("hud_edges", false);
  }();
  return edges;
}

}  // namespace

bool HudEdges() { return Edges().load(std::memory_order_relaxed); }
void SetHudEdges(bool on, bool save) {
  Edges().store(on, std::memory_order_relaxed);
  if (save) nhl::SaveSetting("hud_edges", on ? "1" : "0");
  REXLOG_INFO("[aspect] score bar and banners at the {}", on ? "screen's edges" : "16:9 picture's edges");
}

int Current() { return Index().load(std::memory_order_relaxed); }

void Set(int index) {
  index = std::clamp(index, 0, kChoiceCount - 1);
  Index().store(index, std::memory_order_relaxed);
  nhl::SaveSetting("aspect_ratio", kChoices[index].key);
  REXLOG_INFO("[aspect] {} -> {:.3f}", kChoices[index].key, Wanted());
}

bool SetKey(const char* key) {
  const int index = Find(key);
  if (index < 0) return false;
  Index().store(index, std::memory_order_relaxed);
  REXLOG_INFO("[aspect] {} -> {:.3f}", key, Wanted());
  return true;
}

void SetAvailable() {
  nhl::goal_camera::scene_fov_scale = FovScale;  // before g_available: only then is it ever not 1
  g_available.store(true, std::memory_order_relaxed);
  REXLOG_INFO("[aspect] {} -> {:.3f}", kChoices[Current()].key, Wanted());
}
bool Available() { return g_available.load(std::memory_order_relaxed); }

void SetWindow(int width, int height) {
  if (width < 64 || height < 64) return;  // minimized
  g_window.store(float(width) / float(height), std::memory_order_relaxed);
}

float Wanted() {
  if (!Available()) return kNative;
  float ratio = kChoices[Current()].ratio;
  if (ratio == 0) ratio = std::clamp(g_window.load(std::memory_order_relaxed), kNarrowest, kWidest);
  return std::abs(ratio / kNative - 1) < 0.01f ? kNative : ratio;
}

bool Building() { return t_ratio != 0; }

float FovScale() {
  if (t_ratio == 0 || t_ratio >= kNative) return 1;
  // Down to 3:2 the whole width of the 16:9 view stays. Keeping it in portrait would make the players tiny
  // and bend the picture, so there half of the change (as a power) comes from the sides.
  const float power = std::clamp(0.5f + 0.5f * (t_ratio - 1.0f) / 0.5f, 0.5f, 1.0f);
  return std::pow(kNative / t_ratio, power);
}

}  // namespace nhl::aspect

// The render thread builds the frame's views (camera, shadows, culling) from the director's. Everything in
// here that asks for the shape below gets the chosen one. The simulation asks on other threads.
extern "C" REX_FUNC(sub_83669BA0) {
  using namespace nhl::aspect;
  const float ratio = Wanted();
  t_ratio = ratio != kNative && REX_LOAD_U8(kInMatch) ? ratio : 0;
  g_match_shape.store(t_ratio != 0 ? ratio : kNative, std::memory_order_relaxed);
  __imp__sub_83669BA0(ctx, base);
  t_ratio = 0;
}

// vf+0xE8 (director): width over height, kept in the camera at +756. That copy has to be the same on every
// PC of an online match (documentation/archive/netcode-research/d4-d5-gpu-fps-channels.md, finding 7), so
// only the answer changes.
extern "C" REX_FUNC(sub_83433C88) {
  __imp__sub_83433C88(ctx, base);
  if (nhl::aspect::t_ratio != 0) ctx.f1.f64 = nhl::aspect::t_ratio;
}
