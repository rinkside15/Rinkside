// The picture's shape (F1 > Graphics > Display > Aspect ratio; documentation/renderer.md "Aspect ratio").
// A match is drawn with a wider or taller view; its HUD and every menu stay 16:9 in the middle. Needs the
// direct renderer, which is what calls SetAvailable: without it everything here answers 16:9.

#pragma once

#include <atomic>

namespace nhl::aspect {

inline constexpr float kNative = 16.0f / 9.0f;

struct Choice {
  const char* key;   // nhl_enhancements.ini "aspect_ratio", NHL_ASPECT
  const char* name;  // in the menu
  float ratio;       // width over height, 0 = the window's
};
// "21:9" is 64:27, what screens sold under that name have.
inline constexpr Choice kChoices[] = {
    {"auto", "Auto (match display)", 0.0f},
    {"16:9", "16:9", kNative},
    {"16:10", "16:10", 1.6f},
    {"21:9", "21:9 (ultrawide)", 64.0f / 27.0f},
    {"2.4:1", "2.4:1 (ultrawide)", 2.4f},
    {"32:9", "32:9 (super ultrawide)", 32.0f / 9.0f},
    {"9:16", "9:16 (portrait)", 9.0f / 16.0f},
    {"9:21", "9:21 (long portrait)", 27.0f / 64.0f},
};
inline constexpr int kChoiceCount = int(sizeof(kChoices) / sizeof(kChoices[0]));

// The choice, an index into kChoices. Loaded at the first call; NHL_ASPECT=<key> wins over the saved one.
int Current();
void Set(int index);  // live; saves it
bool SetKey(const char* key);  // live, not saved (rigs: dev_pad "aspect <key>"). False: no such choice.

// Where the score bar and the penalty, offside and replay banners go in a match that isn't 16:9: at the picture's edges, as
// far from them as at 16:9, or (default) where the 16:9 picture in the middle has them. Saved as "hud_edges";
// NHL_HUD_EDGES=0/1 wins over that.
bool HudEdges();
void SetHudEdges(bool on, bool save = true);  // live

// The direct renderer runs (shared/renderer/core/nhl_direct_backend.cpp).
void SetAvailable();
bool Available();

// The game window's size in pixels, for Auto.
void SetWindow(int width, int height);

// Width over height a match is to be shown at now: 16:9 when the renderer can't, or within 1% of it.
float Wanted();

// The render thread is building a match's views with another shape than 16:9 (thread local).
bool Building();

// How much taller the view gets, as a factor on the vertical field of view: 1 unless Building(). Shapes
// narrower than 16:9 need it, or the sides of the rink would be cut off.
float FovScale();

// For what RinkSide draws over or into a match's picture itself. Header only: also built where the setting isn't.
inline std::atomic<float> g_match_shape{kNative};
// Width over height of the match's picture, 16:9 outside one.
inline float MatchShape() { return g_match_shape.load(std::memory_order_relaxed); }
// Where that picture is in a window of this size: the rest is black bars.
struct Picture {
  float x, y, width, height;
};
inline Picture MatchPicture(float width, float height) {
  const float shape = MatchShape(), w = width > height * shape ? height * shape : width, h = w / shape;
  return {(width - w) / 2, (height - h) / 2, w, h};
}

}  // namespace nhl::aspect
