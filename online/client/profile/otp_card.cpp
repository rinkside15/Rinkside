// The online player card (game.custom.playerModule.PlayerModuleComponent,
// fe/ion/game/custom/playermodule/playermodulecomponent.big): the Team Play
// lobby's header, its selected player and View Sessions show a gamertag with
// "Rank", a W-L-OTL record and "LVL". The card asks the online layer for the
// player's attributes 21..25 (wins, losses, OTL, versus rank, skill level):
//   slot = GetUser().LoadUserAttributesSlot(gamertag)   native sub_8326ED88
//   value = GetUser().GetAttributeSlot(slot, attribute) native sub_8326EDE8
// (both registered by sub_832D6D90; they call the user adaptor's vtable +116
// and +120). EA's servers filled those; ours never did, so every card read
// Rank 0, 0-0-0, LVL 1.
//
// Here the card shows the player's Team Play line instead (every finished team
// game: Online Team Play with Club Rules on or off, Drop-In, club games), from
// the match server's /api/players/<name>/otp (the Blaze server counts it from
// the game reports, EashlStats.TeamPlayLine): the record W-L-OTL, points in the rank
// attribute and the player level (1..100, EashlStats.Level) in the skill level one.
// shared/frontend/branding_assets.cpp (WithOtpPlayerCard) relabels those two PTS and LVL. An
// unknown player, or no answer, reads 0, and LVL 1 (where everyone starts).
//
// LoadUserAttributesSlot is watched for the slot each gamertag gets and starts
// the line's fetch (a worker thread; again after kFresh). GetAttributeSlot for
// 21..25 answers from it, waiting up to kWait the first time a player's line
// is still on its way. NHL_OTP_CARD=0 leaves the card as the game had it.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include <rex/hook.h>
#include <rex/logging.h>

#include "generated/default/nhllegacy_init.h"
#include "online/client/profile/name_tags.h"

namespace {
using Clock = std::chrono::steady_clock;
using nhl::name_tags::OtpLine;

constexpr int kWins = 21, kLosses = 22, kOvertimeLosses = 23, kRank = 24, kSkillLevel = 25;
constexpr auto kWait = std::chrono::milliseconds(1500);
constexpr auto kFresh = std::chrono::seconds(60);

bool Enabled() {
  static const bool enabled = [] {
    const char *v = std::getenv("NHL_OTP_CARD");
    return !(v && v[0] == '0');
  }();
  return enabled;
}

struct Line {
  bool done = false;
  std::optional<OtpLine> line;
  Clock::time_point asked;
};

std::mutex g_mutex;
std::condition_variable g_done;
std::unordered_map<std::string, std::shared_ptr<Line>> g_lines;  // by lower-case gamertag
std::unordered_map<int, std::string> g_slots;                    // slot -> lower-case gamertag

std::string Lower(std::string s) {
  for (auto &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// The line's fetch, unless one is fresh or on its way.
void Ask(const std::string &gamertag) {
  const std::string key = Lower(gamertag);
  std::shared_ptr<Line> line;
  {
    std::lock_guard lock(g_mutex);
    auto &known = g_lines[key];
    if (known && (!known->done || Clock::now() - known->asked < kFresh)) return;
    line = std::make_shared<Line>();
    line->asked = Clock::now();
    if (known) line->line = known->line;  // the old line answers until the new one is in
    known = line;
  }
  std::thread([gamertag, line] {
    auto fetched = nhl::name_tags::FetchOtpLine(gamertag);
    if (fetched)
      REXLOG_INFO("[otp-card] {}: {} GP {}-{}-{} {} PTS LVL {} ({}/{} XP)", gamertag, fetched->games, fetched->wins,
                  fetched->losses, fetched->otl, fetched->points, fetched->level, fetched->level_xp, fetched->level_next);
    else
      REXLOG_INFO("[otp-card] {}: no line (unknown player or no answer)", gamertag);
    {
      std::lock_guard lock(g_mutex);
      if (fetched || !line->line) line->line = fetched;
      line->done = true;
    }
    g_done.notify_all();
  }).detach();
}

// The value of a card attribute for the slot's player; nothing for a slot this
// file did not see loaded.
std::optional<int> Value(int slot, int attribute) {
  std::unique_lock lock(g_mutex);
  const auto s = g_slots.find(slot);
  if (s == g_slots.end()) return {};
  const auto it = g_lines.find(s->second);
  if (it == g_lines.end()) return {};
  const auto line = it->second;
  if (!line->done && !line->line)
    g_done.wait_until(lock, line->asked + kWait, [&] { return line->done; });
  const OtpLine v = line->line.value_or(OtpLine{});
  switch (attribute) {
  case kWins: return v.wins;
  case kLosses: return v.losses;
  case kOvertimeLosses: return v.otl;
  case kRank: return v.points;
  case kSkillLevel: return std::max(v.level, 1);
  default: return {};
  }
}

std::string GuestString(uint8_t *base, uint32_t address) {
  std::string out;
  if (!address) return out;
  for (uint32_t i = 0; i < 64; ++i) {
    const char c = char(REX_LOAD_U8(address + i));
    if (!c) break;
    out += c;
  }
  return out;
}

// The native's Apt argument k (0 is the first) as an int.
int IntArg(PPCContext &ctx, uint8_t *base, int k) {
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  call.ctx.r3.u64 = uint32_t(k);
  sub_82465270(call.ctx, base);  // the argument's Apt value
  sub_8247AE78(call.ctx, base);  // as an int
  return call.ctx.r3.s32;
}
}  // namespace

// GetUser().LoadUserAttributesSlot(gamertag) -> slot (an Apt int).
REX_HOOK_RAW(sub_8326ED88) {
  if (!Enabled()) return __imp__sub_8326ED88(ctx, base);
  std::string gamertag;
  {
    rex::CallFrame call(ctx);
    call.ctx.r1.u32 -= 0x70;
    call.ctx.r3.u64 = 0;
    sub_826EF6F8(call.ctx, base);  // argument 0 as a C string ("" if it is none)
    gamertag = GuestString(base, call.ctx.r3.u32);
  }
  __imp__sub_8326ED88(ctx, base);
  if (gamertag.empty() || !ctx.r3.u32) return;
  int slot;
  {
    rex::CallFrame call(ctx);
    call.ctx.r1.u32 -= 0x70;
    call.ctx.r3.u64 = ctx.r3.u32;
    sub_8247AE78(call.ctx, base);
    slot = call.ctx.r3.s32;
  }
  if (slot < 0) return;
  {
    std::lock_guard lock(g_mutex);
    g_slots[slot] = Lower(gamertag);
  }
  REXLOG_INFO("[otp-card] {} loads in slot {}", gamertag, slot);
  Ask(gamertag);
}

// GetUser().GetAttributeSlot(slot, attribute) -> the attribute's Apt value (the card pushes
// the attribute, then the slot: the last push is the first argument).
REX_HOOK_RAW(sub_8326EDE8) {
  if (!Enabled()) return __imp__sub_8326EDE8(ctx, base);
  const int attribute = IntArg(ctx, base, 1);  // "NAME" for the gamertag reads 0
  if (attribute < kWins || attribute > kSkillLevel) return __imp__sub_8326EDE8(ctx, base);
  const int slot = IntArg(ctx, base, 0);
  const auto value = Value(slot, attribute);
  if (!value) return __imp__sub_8326EDE8(ctx, base);
  REXLOG_INFO("[otp-card] slot {} attribute {} = {}", slot, attribute, *value);
  rex::CallFrame call(ctx);
  call.ctx.r1.u32 -= 0x70;
  call.ctx.r3.u64 = uint32_t(*value);
  sub_82478EB8(call.ctx, base);  // a new Apt int
  ctx.r3.u64 = call.ctx.r3.u32;
}
