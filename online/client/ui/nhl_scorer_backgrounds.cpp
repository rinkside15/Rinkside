#include "online/client/ui/nhl_card_art.h"
#include "online/client/ui/nhl_card_draw.h"
#include "online/client/ui/nhl_scorer_backgrounds.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>
#include <unordered_map>

#include <rex/logging.h>

#include "shared/renderer/core/nhl_settings.h"
#include "online/client/profile/account.h"
#include "online/client/lobby/lobby_pictures.h"
#include "online/client/profile/name_tags.h"

namespace nhl::ui::scorer_backgrounds {

ImU32 Color(uint32_t rgb, float alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(std::clamp(alpha, 0.0f, 1.0f) * 255));
}

uint32_t Mix(uint32_t rgb, uint32_t to, float t) {
  uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const float a = float((rgb >> shift) & 0xFF), b = float((to >> shift) & 0xFF);
    out |= uint32_t(std::lround(a + (b - a) * t)) << shift;
  }
  return out;
}

uint32_t MainColor(const uint8_t* rgba, size_t pixels) {
  // Hue buckets weighted by how vivid each pixel is; the heaviest bucket's average wins.
  constexpr int kBuckets = 12;
  double weight[kBuckets] = {}, sum[kBuckets][3] = {}, all[3] = {}, total = 0;
  for (size_t i = 0; i < pixels; ++i) {
    const uint8_t* p = rgba + 4 * i;
    if (p[3] < 128) continue;
    const float r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), chroma = mx - mn;
    for (int k = 0; k < 3; ++k) all[k] += p[k];
    total += 1;
    if (chroma < 0.12f || mx < 0.15f) continue;  // grey, black or white: no hue
    float hue = mx == r ? std::fmod((g - b) / chroma, 6.0f) : mx == g ? (b - r) / chroma + 2 : (r - g) / chroma + 4;
    if (hue < 0) hue += 6;
    const int bucket = std::min(kBuckets - 1, int(hue / 6 * kBuckets));
    const double w = chroma * mx;
    weight[bucket] += w;
    for (int k = 0; k < 3; ++k) sum[bucket][k] += w * p[k];
  }
  if (total == 0) return kNoPicture;
  int best = 0;
  for (int i = 1; i < kBuckets; ++i)
    if (weight[i] > weight[best]) best = i;
  uint32_t rgb = 0;
  // A picture with little colour keeps its average (a grey card for a grey picture).
  if (weight[best] < total * 0.02) {
    for (int k = 0; k < 3; ++k) rgb |= uint32_t(all[k] / total) << (16 - 8 * k);
  } else {
    for (int k = 0; k < 3; ++k) rgb |= uint32_t(std::clamp(sum[best][k] / weight[best], 0.0, 255.0)) << (16 - 8 * k);
  }
  // Under white text: not near-white, not near-black.
  const float luma = 0.299f * float(rgb >> 16) + 0.587f * float((rgb >> 8) & 0xFF) + 0.114f * float(rgb & 0xFF);
  if (luma > 170) rgb = Mix(rgb, 0x000000, (luma - 170) / luma + 0.1f);
  if (luma < 40) rgb = Mix(rgb, 0xFFFFFF, 0.25f);
  return rgb;
}

namespace {
// Piracy Screen (secret: the Konami code in the menus, online/client/profile/konami.h): the "anti-piracy screen" clip
// itself, a frame of it (PictureOf). The face goes where the background's centrepiece goes; the
// frame's dark edges fade into black across the rest of the card. It opens as the clip does, zoomed
// in and blurred, settling in over a second and a half; then a slow breath and the red of the eyes
// pulsing.
void PiracyScreen(const Canvas& c) {
  const float h = c.max.y - c.min.y;
  auto* d = c.draw;
  const Stage st = StageOf(c);
  const float t = float(c.time), a = c.alpha;
  const bool focus = c.HasFocus();
  d->AddRectFilled(c.min, c.max, Color(0x000000, a));
  ImVec2 px;
  const ImTextureID tex = PictureOf(Picture::kPiracyScreen, &px);
  d->PushClipRect(c.min, c.max, true);
  if (tex && px.y > 0) {
    const float settle = std::clamp(t / 1.6f, 0.0f, 1.0f), left = (1 - settle) * (1 - settle);
    const float zoom = 1.0f + 0.45f * left + 0.025f * (1 - std::cos(t * 0.8f));
    const float fh = (focus ? (c.focus_max.y - c.focus_min.y) : h) * 1.12f * zoom, fw = fh * px.x / px.y;
    // The face (between the eyes, over the nose) is at (0.47, 0.42) of the frame.
    const ImVec2 at(st.fx, focus ? st.cy : c.min.y + h * 0.5f);
    const ImVec2 p0(at.x - fw * 0.47f, at.y - fh * 0.42f), p1(p0.x + fw, p0.y + fh);
    const float bright = 0.35f + 0.65f * settle;
    d->AddImage(tex, p0, p1, ImVec2(0, 0), ImVec2(1, 1), Color(0xFFFFFF, a * bright));
    // The opening blur: copies spread round it, gone as it settles.
    if (left > 0.01f)
      for (int k = 0; k < 6; ++k) {
        const float ang = 6.2832f * float(k) / 6, r = 10 * st.u * left;
        const ImVec2 o(std::cos(ang) * r, std::sin(ang) * r);
        d->AddImage(tex, ImVec2(p0.x + o.x, p0.y + o.y), ImVec2(p1.x + o.x, p1.y + o.y), ImVec2(0, 0), ImVec2(1, 1),
                    Color(0xFFFFFF, a * 0.30f * left));
      }
    // The eyes' red, pulsing (additive-looking: a soft red glow over each).
    const float pulse = 0.5f + 0.5f * std::sin(t * 2.4f);
    for (const float ex : {0.367f, 0.573f})
      Glow(d, ImVec2(p0.x + fw * ex, p0.y + fh * 0.37f), fw * 0.035f, fh * 0.04f, 0xFF2010, a * settle * 0.35f * pulse);
    // The frame's edges into black.
    const float edge = fw * 0.10f;
    const ImU32 on = Color(0x000000, a), off = Color(0x000000, 0);
    d->AddRectFilledMultiColor(p0, ImVec2(p0.x + edge, p1.y), on, off, off, on);
    d->AddRectFilledMultiColor(ImVec2(p1.x - edge, p0.y), p1, off, on, on, off);
  }
  // It is a tape: scan lines, a band of lost tracking rolling up it, the player's own lettering.
  const Scene sc(c);
  for (float y = -37; y < 37; y += 2.4f) sc.Box(sc.Left(), y, sc.Right(), y + 0.9f, 0x000000, 0.35f);
  const float roll = 44 - std::fmod(t * 23, 96.0f);
  for (int i = 0; i < 26; ++i) {
    const float x = sc.Across(Hash(i + int(t * 14) * 26, 97)), y = roll + 7 * Hash(i + int(t * 14) * 26, 98);
    sc.Box(x, y, x + 4 + 20 * Hash(i, 99), y + 0.8f, 0xFFFFFF, 0.35f);
  }
  sc.Fade(sc.Left(), roll, sc.Right(), roll + 8, 0xC8D4FF, 0xC8D4FF, 0.05f, 0.16f);
  if (!focus) {
    char clock[24];
    std::snprintf(clock, sizeof(clock), "SP 0:%02d:%02d", int(t) / 60 % 60, int(t) % 60);
    if (std::fmod(t, 1.0f) < 0.7f) sc.Tri({-88, -31}, {-88, -23}, {-81, -27}, 0xFFFFFF, 0.9f), sc.Text("PLAY", -67, -27, 9, 0xFFFFFF, 0.9f);
    sc.Text(clock, 74, 28, 8.4f, 0xFFFFFF, 0.8f);
  }
  Scrim(c, 0x000000, 0.55f);
  d->PopClipRect();
  Edge(c, 0x8A1010, 0.5f);
}

// Every background, by id. Append new ones; never rename or reuse an id. All but Piracy Screen are painted
// pictures (nhl_card_art.cpp).
// Challenges climb from a first evening's play to a season's.
constexpr const char* kRedeem = "Redeem a random card in the launcher every 5 EASHL games";
constexpr Background kBackgrounds[] = {
    {"classic", "Classic", Classic, "", Stat::kNone, 0},
    {"frozen_pond", "Frozen Pond", FrozenPond, "Play 25 EASHL games", Stat::kGames, 25},
    {"retro_arcade", "Retro Arcade", RetroArcade, "Score 25 EASHL goals", Stat::kGoals, 25},
    {"neon", "Neon", Neon, "Get 50 EASHL assists", Stat::kAssists, 50},
    {"zamboni", "Zamboni", Zamboni, "Win 50 EASHL games", Stat::kWins, 50},
    {"broadcast", "Broadcast", Broadcast, "Reach 150 EASHL points", Stat::kPoints, 150},
    {"tournament_champion", "Tournament Champion", TournamentChampion, "Win a RinkSide tournament",
     Stat::kGranted, 1},
    // The internet's own looks, for climbing the player level.
    {"frutiger_aero", "Frutiger Aero", FrutigerAero, "Reach player level 10", Stat::kLevel, 10},
    {"frutiger_metro", "Frutiger Metro", FrutigerMetro, "Reach player level 20", Stat::kLevel, 20},
    {"y2k_chrome", "Y2K Chrome", Y2kChrome, "Reach player level 35", Stat::kLevel, 35},
    {"vaporwave", "Vaporwave", Vaporwave, "Reach player level 50", Stat::kLevel, 50},
    {"northern_lights", "Northern Lights", NorthernLights, "Play 100 EASHL games", Stat::kGames, 100},
    {"goal_light", "Goal Light", GoalLight, "Score 100 EASHL goals", Stat::kGoals, 100},
    // Secret: not listed anywhere until unlocked (online/client/profile/konami.h).
    {"piracy_screen", "Piracy Screen", PiracyScreen, "", Stat::kSecret, 1},
    // At random, one for every five EASHL games, redeemed in the launcher.
    {"duck_pond", "Duck Pond", DuckPond, kRedeem, Stat::kRandom, 1},
    {"shark_week", "Shark Week", SharkWeek, kRedeem, Stat::kRandom, 1},
    {"space_cat", "Space Cat", SpaceCat, kRedeem, Stat::kRandom, 1},
    {"penguin_slide", "Penguin Slide", PenguinSlide, kRedeem, Stat::kRandom, 1},
    {"angry_goose", "Angry Goose", AngryGoose, kRedeem, Stat::kRandom, 1},
    {"octo_toss", "Octo Toss", OctoToss, kRedeem, Stat::kRandom, 1},
    {"capybara_spa", "Capybara Spa", CapybaraSpa, kRedeem, Stat::kRandom, 1},
    {"dino_skate", "Dino Skate", DinoSkate, kRedeem, Stat::kRandom, 1},
    {"jellyfish_drift", "Jellyfish Drift", JellyfishDrift, kRedeem, Stat::kRandom, 1},
    {"crab_rave", "Crab Rave", CrabRave, kRedeem, Stat::kRandom, 1},
    {"koi_pond", "Koi Pond", KoiPond, kRedeem, Stat::kRandom, 1},
    {"trash_panda", "Trash Panda", TrashPanda, kRedeem, Stat::kRandom, 1},
    {"yeti_sighting", "Yeti Sighting", YetiSighting, kRedeem, Stat::kRandom, 1},
    {"pizza_party", "Pizza Party", PizzaParty, kRedeem, Stat::kRandom, 1},
    {"donut_shop", "Donut Shop", DonutShop, kRedeem, Stat::kRandom, 1},
    {"ramen_night", "Ramen Night", RamenNight, kRedeem, Stat::kRandom, 1},
    {"sushi_train", "Sushi Train", SushiTrain, kRedeem, Stat::kRandom, 1},
    {"movie_night", "Movie Night", MovieNight, kRedeem, Stat::kRandom, 1},
    {"maple_stack", "Maple Stack", MapleStack, kRedeem, Stat::kRandom, 1},
    {"beam_me_up", "Beam Me Up", BeamMeUp, kRedeem, Stat::kRandom, 1},
    {"potion_lab", "Potion Lab", PotionLab, kRedeem, Stat::kRandom, 1},
    {"ghost_party", "Ghost Party", GhostParty, kRedeem, Stat::kRandom, 1},
    {"disco_fever", "Disco Fever", DiscoFever, kRedeem, Stat::kRandom, 1},
    {"kaiju_attack", "Kaiju Attack", KaijuAttack, kRedeem, Stat::kRandom, 1},
    {"pixel_quest", "Pixel Quest", PixelQuest, kRedeem, Stat::kRandom, 1},
    {"pinball", "Pinball", Pinball, kRedeem, Stat::kRandom, 1},
    {"claw_machine", "Claw Machine", ClawMachine, kRedeem, Stat::kRandom, 1},
    {"bubble_hockey", "Bubble Hockey", BubbleHockey, kRedeem, Stat::kRandom, 1},
    {"lava_lamp", "Lava Lamp", LavaLamp, kRedeem, Stat::kRandom, 1},
    {"mixtape", "Mixtape", Mixtape, kRedeem, Stat::kRandom, 1},
    {"flying_toast", "Flying Toast", FlyingToast, kRedeem, Stat::kRandom, 1},
    {"screensaver", "Screensaver", Screensaver, kRedeem, Stat::kRandom, 1},
    {"cherry_blossom", "Cherry Blossom", CherryBlossom, kRedeem, Stat::kRandom, 1},
    {"campfire", "Campfire", Campfire, kRedeem, Stat::kRandom, 1},
    {"thunderstorm", "Thunderstorm", Thunderstorm, kRedeem, Stat::kRandom, 1},
    {"great_wave", "Great Wave", GreatWave, kRedeem, Stat::kRandom, 1},
    {"snow_globe", "Snow Globe", SnowGlobe, kRedeem, Stat::kRandom, 1},
    {"hot_air_balloons", "Hot Air Balloons", HotAirBalloons, kRedeem, Stat::kRandom, 1},
    {"comic_pow", "Comic Pow", ComicPow, kRedeem, Stat::kRandom, 1},
    {"chalk_talk", "Chalk Talk", ChalkTalk, kRedeem, Stat::kRandom, 1},
};

}  // namespace

const Background* All(size_t* count) {
  *count = std::size(kBackgrounds);
  return kBackgrounds;
}

const Background& Find(std::string_view id) {
  for (const auto& b : kBackgrounds)
    if (id == b.id) return b;
  for (const auto& b : kBackgrounds)
    if (kDefault == b.id) return b;
  return kBackgrounds[0];
}

int ProgressOf(const Background& b, const Progress& p) {
  switch (b.stat) {
    case Stat::kGoals: return p.goals;
    case Stat::kAssists: return p.assists;
    case Stat::kPoints: return p.points;
    case Stat::kGames: return p.games;
    case Stat::kWins: return p.wins;
    case Stat::kLevel: return std::max(p.level, 0);
    default: return 0;
  }
}

namespace {
// What the match server keeps about your backgrounds (GET /api/card-backgrounds): fetched when
// first asked for, again after a minute and after each equip, on a thread of its own.
struct ServerState {
  std::mutex mutex;
  bool known = false, fetching = false;
  std::chrono::steady_clock::time_point at{};
  std::string user;      // whose state this is
  std::string equipped;  // as the server has it
  std::unordered_map<std::string, bool> unlocked;
  std::string pending;   // an equip on its way
  std::string error;     // why the last equip didn't take ("" when it did)
  // Settings to write, on the UI thread (Equipped()): the settings file is read, changed and
  // written whole, so the workers leave it to the thread that saves the others.
  std::vector<std::pair<std::string, std::string>> to_save;
  bool synced = false, synced_read = false;  // scorer_card_bg_synced, read on the UI thread
};
ServerState& State() {
  static ServerState s;
  return s;
}

void Refresh(bool force) {
  ServerState& s = State();
  const std::string me = nhl::account::Username();
  {
    std::lock_guard lock(s.mutex);
    if (!s.synced_read) {
      s.synced_read = true;
      s.synced = nhl::LoadString("scorer_card_bg_synced", "") == "1";
    }
    if (s.user != me) {  // signed in as someone else: forget the last one's
      s.user = me;
      s.known = false;
      s.equipped.clear();
      s.unlocked.clear();
      s.error.clear();
      force = true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (me.empty() || s.fetching || (!force && now - s.at < std::chrono::seconds(60))) return;
    s.fetching = true;
    s.at = now;
  }
  const std::string local = nhl::LoadString("scorer_card_bg", std::string(kDefault));
  std::thread([me, local] {
    const auto got = nhl::account::FetchCardBackgrounds();
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    s.fetching = false;
    if (!got || s.user != me) return;
    s.known = true;
    s.equipped = got->equipped;
    s.unlocked.clear();
    for (const auto& e : got->list) s.unlocked[e.id] = e.unlocked;
    // Before the server kept them, the choice was only in the settings file: the first time,
    // give the server that one if it agrees it's unlocked. After that the file follows the server.
    const bool synced = s.synced;
    if (!synced) {
      s.synced = true;
      s.to_save.emplace_back("scorer_card_bg_synced", "1");
    }
    if (!synced && s.pending.empty() && local != s.equipped && s.unlocked[local]) {
      s.pending = local;
      std::thread([local] {
        const std::string error = nhl::account::EquipCardBackground(local);
        REXLOG_INFO("[scorer-card] server equip {} (kept from before): {}", local, error.empty() ? "ok" : error);
        ServerState& s = State();
        std::lock_guard lock(s.mutex);
        s.pending.clear();
        if (error.empty()) s.equipped = local;
        else s.to_save.emplace_back("scorer_card_bg", s.equipped);
      }).detach();
    } else if (local != s.equipped) {
      s.to_save.emplace_back("scorer_card_bg", s.equipped);
    }
  }).detach();
}
}  // namespace

uint32_t PictureColorOf(std::string_view gamertag) {
  const auto pic = nhl::lobby_pictures::PictureForName(std::string(gamertag));
  if (!pic || pic->rgba.size() < 4) return kNoPicture;
  static std::mutex mutex;
  static std::unordered_map<std::string, uint32_t> colours;  // by picture address
  std::lock_guard lock(mutex);
  auto it = colours.find(pic->url);
  if (it == colours.end()) {
    if (colours.size() > 256) colours.clear();
    it = colours.emplace(pic->url, MainColor(pic->rgba.data(), pic->rgba.size() / 4)).first;
  }
  return it->second;
}

bool Unlocked(const Background& b, const Progress& p) {
  if (b.stat == Stat::kNone) return true;
  {  // The server decides once it has answered (its own grants included).
    Refresh(false);
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    if (s.known) {
      const auto it = s.unlocked.find(b.id);
      return it != s.unlocked.end() && it->second;
    }
  }
  // Until then: the grants on your profile, then the challenge against your line.
  for (const auto& id : p.granted)
    if (id == b.id) return true;
  if (b.stat == Stat::kGranted || b.stat == Stat::kSecret || b.stat == Stat::kRandom) return false;
  return p.known && ProgressOf(b, p) >= b.need;
}

std::string Equipped() {
  Refresh(false);
  ServerState& s = State();
  std::vector<std::pair<std::string, std::string>> save;
  {
    std::lock_guard lock(s.mutex);
    save.swap(s.to_save);
  }
  for (const auto& [key, value] : save) nhl::SaveSetting(key, value);
  std::lock_guard lock(s.mutex);
  if (!s.pending.empty()) return s.pending;
  // The server's (kept in the settings file too, for when it can't be reached).
  if (s.known) return s.equipped;
  return nhl::LoadString("scorer_card_bg", std::string(kDefault));
}

void Equip(std::string_view id) {
  const std::string want(id);
  {
    ServerState& s = State();
    std::lock_guard lock(s.mutex);
    s.pending = want;
    s.error.clear();
  }
  std::thread([want] {
    const std::string error = nhl::account::EquipCardBackground(want);
    if (error.empty()) nhl::name_tags::Forget(nhl::account::Username());  // your profile shows it to everyone
    REXLOG_INFO("[scorer-card] server equip {}: {}", want, error.empty() ? "ok" : error);
    {
      ServerState& s = State();
      std::lock_guard lock(s.mutex);
      s.pending.clear();
      s.error = error;
      if (error.empty()) {
        s.equipped = want;
        s.to_save.emplace_back("scorer_card_bg", want);
      }
    }
    Refresh(true);
  }).detach();
}

bool Listed(const Background& b, const Progress& p) { return b.stat != Stat::kSecret || Unlocked(b, p); }

namespace {
struct SecretState {
  std::mutex mutex;
  bool busy = false;
  Secret last;
};
SecretState& Secrets() {
  static SecretState s;
  return s;
}
}  // namespace

void UnlockSecret(std::string_view code) {
  SecretState& ss = Secrets();
  {
    std::lock_guard lock(ss.mutex);
    if (ss.busy) return;
    ss.busy = true;
  }
  std::thread([code = std::string(code)] {
    std::string id;
    const std::string error = nhl::account::UnlockCardSecret(code, &id);
    REXLOG_INFO("[scorer-card] secret {}: {}", code, error.empty() ? "unlocked " + id : error);
    if (error.empty() && !id.empty()) {
      ServerState& s = State();
      std::lock_guard lock(s.mutex);
      s.unlocked[id] = true;
    }
    {
      SecretState& ss = Secrets();
      std::lock_guard lock(ss.mutex);
      ss.busy = false;
      ss.last.serial++;
      ss.last.id = error.empty() ? id : "";
      ss.last.error = error;
    }
    if (error.empty()) Refresh(true);
  }).detach();
}

Secret LastSecret() {
  SecretState& ss = Secrets();
  std::lock_guard lock(ss.mutex);
  return ss.last;
}

std::string EquipError() {
  ServerState& s = State();
  std::lock_guard lock(s.mutex);
  return s.error;
}

std::string ForGamertag(std::string_view gamertag) {
  static const std::string forced = [] {
    const char* v = std::getenv("NHL_SCORER_BANNER_BG");
    return std::string(v ? v : "");
  }();
  if (!forced.empty()) return forced;
  // Yours: what you equipped (the menu only lets you equip unlocked ones).
  const std::string me = nhl::account::Username();
  const auto lower = [](std::string_view s) {
    std::string out(s);
    for (auto& ch : out) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return out;
  };
  if (!me.empty() && lower(me) == lower(gamertag)) return std::string(Find(Equipped()).id);
  // Everyone else: the one their profile on the match server names.
  return std::string(Find(nhl::name_tags::CardBackground(gamertag)).id);
}

}  // namespace nhl::ui::scorer_backgrounds
