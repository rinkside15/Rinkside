#include "online/client/ui/nhl_rating_card.h"
#include "online/client/profile/account.h"

#include <imgui.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <rex/logging.h>

#include "online/client/ui/nhl_chat_overlay.h"
#include "online/client/social/chat.h"
#include "shared/performance/frame_pacing.h"

namespace nhl::ui {
namespace {

using Microsoft::WRL::ComPtr;

// The launcher's ranks (launcher/app/src/profile.rs, rank_index): lower bound, color, icon
// resource (shared/assets/branding/branding.rc.in).
struct Rank {
  const char* name;
  int from;
  uint32_t color;
  int resource;
};
constexpr Rank kRanks[] = {
    {"Rookie", 0, 0xA6B8CC, 10206},     {"Prospect", 900, 0x66D6AD, 10207},
    {"Starter", 1100, 0x66B8FF, 10208}, {"All-Star", 1300, 0xC294F5, 10209},
    {"Hall of Fame", 1500, 0xF0BF59, 10210},
};
constexpr int kRankCount = int(std::size(kRanks));
constexpr int kIconPixels = 192;

struct Icon {
  ImVec2 uv0, uv1;
  bool ready = false;
};
Icon g_icons[kRankCount];

int RankIndex(const std::string& name) {
  for (int i = 0; i < kRankCount; ++i)
    if (name == kRanks[i].name) return i;
  return -1;
}

ImU32 Color(uint32_t rgb, float alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(alpha, 0.0f, 1.0f) * 255));
}

// The icon PNG from the exe's resources, scaled to size x size straight RGBA.
std::vector<uint8_t> DecodeIcon(int resource, int size) {
  HMODULE module = GetModuleHandleW(nullptr);
  HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
  if (!found) return {};
  const DWORD length = SizeofResource(module, found);
  auto* data = static_cast<BYTE*>(LockResource(LoadResource(module, found)));
  if (!data || !length) return {};
  ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
    return {};
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(data, length)) ||
      FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(frame.Get(), size, size, WICBitmapInterpolationModeHighQualityCubic)) ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                   0, WICBitmapPaletteTypeCustom)))
    return {};
  std::vector<uint8_t> pixels(size_t(size) * size * 4);
  if (FAILED(converter->CopyPixels(nullptr, size * 4, UINT(pixels.size()), pixels.data()))) return {};
  return pixels;
}

void DrawIcon(ImDrawList* draw, int rank, ImVec2 center, float size, float alpha) {
  if (rank < 0 || !g_icons[rank].ready) return;
  const ImVec2 a(center.x - size / 2, center.y - size / 2), b(center.x + size / 2, center.y + size / 2);
  draw->AddImage(ImGui::GetIO().Fonts->TexRef, a, b, g_icons[rank].uv0, g_icons[rank].uv1,
                 IM_COL32(255, 255, 255, int(alpha * 255)));
}

// A soft disc of light behind the icon (stacked translucent circles).
void Glow(ImDrawList* draw, ImVec2 center, float radius, uint32_t rgb, float alpha) {
  for (int i = 10; i >= 1; --i)
    draw->AddCircleFilled(center, radius * float(i) / 10.0f, Color(rgb, alpha * 0.06f), 48);
}

constexpr float kSlideIn = 0.35f, kHold = 10.0f, kFadeOut = 0.8f;

}  // namespace

std::vector<uint8_t> DecodePngResource(int resource, int size) { return DecodeIcon(resource, size); }

void DrawRankIcon(ImDrawList* draw, int rank, ImVec2 center, float size, float alpha) {
  DrawIcon(draw, rank, center, size, alpha);
}

void NhlRatingCard::AddIcons(ImFontAtlas* atlas) {
  const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  std::vector<uint8_t> decoded[kRankCount];
  ImFontAtlasRectId ids[kRankCount];
  for (int i = 0; i < kRankCount; ++i) {
    decoded[i] = DecodeIcon(kRanks[i].resource, kIconPixels);
    ids[i] = decoded[i].empty() ? ImFontAtlasRectId_Invalid : atlas->AddCustomRect(kIconPixels, kIconPixels);
  }
  // Build now so the icon pixels can be written before the drawer uploads the
  // atlas (it asks for the same RGBA32 data).
  unsigned char* pixels = nullptr;
  int width = 0, height = 0;
  atlas->GetTexDataAsRGBA32(&pixels, &width, &height);
  int loaded = 0;
  for (int i = 0; i < kRankCount; ++i) {
    ImFontAtlasRect rect;
    if (ids[i] == ImFontAtlasRectId_Invalid || !pixels || !atlas->GetCustomRect(ids[i], &rect)) continue;
    for (int y = 0; y < kIconPixels; ++y)
      std::memcpy(pixels + (size_t(rect.y + y) * width + rect.x) * 4, decoded[i].data() + size_t(y) * kIconPixels * 4,
                  size_t(kIconPixels) * 4);
    g_icons[i] = {rect.uv0, rect.uv1, true};
    ++loaded;
  }
  REXLOG_INFO("[rating-card] {} rank icons in the UI atlas", loaded);
  if (SUCCEEDED(com)) CoUninitialize();
}

NhlRatingCard::NhlRatingCard(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {
  std::thread(Poll, shared_).detach();
}

NhlRatingCard::~NhlRatingCard() { shared_->stop = true; }

void NhlRatingCard::Poll(std::shared_ptr<Shared> shared) {
  if (nhl::account::Username().empty()) return;
  const bool preview = std::getenv("NHL_RATING_CARD_TEST") != nullptr;
  std::optional<std::string> seen;  // the latest counted game when we started
  auto last_played = std::chrono::steady_clock::time_point{};
  auto next = std::chrono::steady_clock::now();
  bool was_playing = false;
  while (!shared->stop) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const auto now = std::chrono::steady_clock::now();
    const bool playing = nhl::chat::Connected() && nhl::frame_pacing::InGameplay();
    if (playing) last_played = now;
    // Play just stopped: drop the minute-long wait scheduled during the match, so the
    // 4 s polling starts now (the result is counted ~2 s after the final whistle).
    if (was_playing && !playing) next = now;
    was_playing = playing;
    if (now < next) continue;
    // Every 4 s for 3 minutes after an online match's play stops (the result is
    // counted once both sides report, so none can come while it's on); otherwise
    // once a minute.
    const bool active = !playing && last_played.time_since_epoch().count() &&
                        now - last_played < std::chrono::minutes(3);
    next = now + (active || preview ? std::chrono::seconds(4) : std::chrono::seconds(60));
    // The account name, read each time: a rename while the game runs is followed (online/client/profile/account.h).
    const auto result = nhl::name_tags::LastRanked(nhl::account::Username(), 3000);
    if (shared->stop) return;
    if (!result) continue;
    if (!seen) {
      seen = result->match_id;
      if (!preview) continue;
    } else if (*seen == result->match_id) {
      continue;
    }
    seen = result->match_id;
    REXLOG_INFO("[rating-card] ranked result {}: {:+} to {}", result->match_id, result->change, result->rating);
    std::lock_guard lock(shared->mutex);
    shared->pending = result;
  }
}

void NhlRatingCard::OnDraw(ImGuiIO& io) {
  {
    std::lock_guard lock(shared_->mutex);
    if (shared_->pending) {
      shown_ = std::move(shared_->pending);
      shared_->pending.reset();
      shown_at_ = ImGui::GetTime();
    }
  }
  if (!shown_) return;
  const auto& r = *shown_;
  const float t = float(ImGui::GetTime() - shown_at_);
  if (t > kSlideIn + kHold + kFadeOut) {
    shown_.reset();
    return;
  }
  const float in = std::clamp(t / kSlideIn, 0.0f, 1.0f);
  const float ease = 1.0f - (1.0f - in) * (1.0f - in);
  const float alpha = t > kSlideIn + kHold ? 1.0f - (t - kSlideIn - kHold) / kFadeOut : ease;

  const float s = std::clamp(io.DisplaySize.y / 1080.0f, 0.5f, 3.0f);
  const float w = 620 * s, h = 210 * s;
  const float x = (io.DisplaySize.x - w) / 2, y = (-h + (60 * s + h) * ease);
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  ImFont* font = ChatFont() ? ChatFont() : ImGui::GetFont();
  const float base = ChatFont() ? 26.0f : 13.0f;

  const int rank = RankIndex(r.rank);
  const int before = RankIndex(r.rank_before);
  const bool placed = rank >= 0;
  const uint32_t accent = placed ? kRanks[rank].color : 0xF26A21;

  // Panel: the menus' navy with an accent stripe in the rank color.
  draw->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(8, 20, 38, int(230 * alpha)));
  draw->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + 4 * s), Color(accent, alpha));
  draw->AddRectFilled(ImVec2(x, y + h - 2 * s), ImVec2(x + w, y + h), Color(0xF26A21, alpha * 0.9f));

  // Icon column; a promotion glows and pulses.
  const ImVec2 icon(x + 110 * s, y + h / 2 + 4 * s);
  if (placed) {
    if (r.promoted) {
      const float pulse = 0.75f + 0.25f * std::sin(t * 4.0f);
      Glow(draw, icon, 105 * s * pulse, accent, alpha);
    }
    DrawIcon(draw, rank, icon, 160 * s, alpha);
  } else {
    draw->AddCircle(icon, 62 * s, Color(0x8FA3BF, alpha * 0.8f), 48, 3 * s);
    const char* q = "?";
    const ImVec2 qs = font->CalcTextSizeA(base * 2.4f * s, FLT_MAX, 0, q);
    draw->AddText(font, base * 2.4f * s, ImVec2(icon.x - qs.x / 2, icon.y - qs.y / 2), Color(0xFFFFFF, alpha * 0.9f), q);
  }

  // Text column.
  const float tx = x + 225 * s;
  float ty = y + 18 * s;
  const auto text = [&](const std::string& str, float size, uint32_t rgb, float a, float at_x, float at_y) {
    draw->AddText(font, size * s, ImVec2(at_x + 1.5f * s, at_y + 1.5f * s), IM_COL32(0, 0, 0, int(160 * a * alpha)),
                  str.c_str());
    draw->AddText(font, size * s, ImVec2(at_x, at_y), Color(rgb, a * alpha), str.c_str());
    return font->CalcTextSizeA(size * s, FLT_MAX, 0, str.c_str());
  };
  // A rank from Unranked is the end of placement, not a promotion.
  std::string header = r.promoted && placed ? (before < 0 ? "RANK REVEALED" : "PROMOTED")
                       : r.forfeit           ? "RANKED RESULT  -  FORFEIT"
                                             : "RANKED RESULT";
  text(header, base * 0.7f, r.promoted && placed ? accent : 0x9FB3CC, 1.0f, tx, ty);
  ty += 26 * s;

  // Rating counting from the old value, then the change.
  const float count = std::clamp((t - kSlideIn) / 1.2f, 0.0f, 1.0f);
  const int shown_rating = int(std::lround(r.rating - r.change * (1.0f - count)));
  const ImVec2 big = text(std::to_string(shown_rating), base * 2.1f, 0xFFFFFF, 1.0f, tx, ty);
  char delta[16];
  std::snprintf(delta, sizeof(delta), "%+d", r.change);
  text(delta, base * 1.2f, r.change >= 0 ? 0x6CE38A : 0xFF6B6B, 1.0f, tx + big.x + 14 * s, ty + big.y * 0.32f);
  ty += big.y + 2 * s;

  if (placed) {
    std::string name = kRanks[rank].name;
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);
    const ImVec2 rn = text(name, base * 0.95f, accent, 1.0f, tx, ty);
    if (r.promoted && before >= 0 && before != rank) {
      // Where it came from: the old rank's small icon and name.
      std::string from = kRanks[before].name;
      std::transform(from.begin(), from.end(), from.begin(), ::toupper);
      const float fx = tx + rn.x + 18 * s;
      text("FROM", base * 0.55f, 0x8FA3BF, 1.0f, fx, ty + 6 * s);
      DrawIcon(draw, before, ImVec2(fx + 62 * s, ty + rn.y / 2), 30 * s, alpha);
      text(from, base * 0.55f, kRanks[before].color, 1.0f, fx + 82 * s, ty + 6 * s);
    }
    ty += rn.y + 10 * s;
    // Progress through this rank towards the next.
    const int lower = kRanks[rank].from;
    const int upper = rank + 1 < kRankCount ? kRanks[rank + 1].from : lower;
    const float bw = w - (tx - x) - 30 * s, bh = 10 * s;
    const auto fraction = [&](float rating) {
      return upper > lower ? std::clamp((rating - lower) / float(upper - lower), 0.0f, 1.0f) : 1.0f;
    };
    const float from_f = r.promoted ? 0.0f : fraction(float(r.rating - r.change));
    const float fill = from_f + (fraction(float(r.rating)) - from_f) * count;
    draw->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + bw, ty + bh), IM_COL32(255, 255, 255, int(40 * alpha)), 4 * s);
    draw->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + bw * fill, ty + bh), Color(accent, alpha), 4 * s);
    ty += bh + 6 * s;
    char next[64];
    if (upper > lower && r.to_next && !r.next_rank.empty())
      std::snprintf(next, sizeof(next), "%d TO %s", *r.to_next, r.next_rank.c_str());
    else
      std::snprintf(next, sizeof(next), "TOP RANK");
    std::string label = next;
    std::transform(label.begin(), label.end(), label.begin(), ::toupper);
    text(label, base * 0.55f, 0x9FB3CC, 1.0f, tx, ty);
  } else {
    // Still placing: one pip per placement game.
    char label[48];
    std::snprintf(label, sizeof(label), "PLACEMENT %d/%d", r.placement_played, r.placement_required);
    const ImVec2 pl = text(label, base * 0.95f, 0xFFFFFF, 1.0f, tx, ty);
    ty += pl.y + 12 * s;
    for (int i = 0; i < r.placement_required && i < 10; ++i) {
      const ImVec2 c(tx + 9 * s + i * 26 * s, ty + 6 * s);
      if (i < r.placement_played)
        draw->AddCircleFilled(c, 8 * s, Color(0xF26A21, alpha), 20);
      else
        draw->AddCircle(c, 8 * s, Color(0x8FA3BF, alpha), 20, 2 * s);
    }
    text("RANK REVEALED AFTER PLACEMENT", base * 0.5f, 0x9FB3CC, 1.0f, tx, ty + 20 * s);
  }
}

}  // namespace nhl::ui
