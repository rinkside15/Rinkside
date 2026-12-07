// HUT: training (and the head coach) boost a player's ratings in a game, not just his card.
//
// A HUT game's team builder sub_82F82668(service, ?, entries, team) takes the club's 20
// squad entries of 120 bytes (made by sub_82F82DE0 from the club's cards):
//   +0   player id                 +16  position (5 = goalie)
//   +52  five u32 category boosts: the card's boosted category minus its base
//        (sub_82FB21B8(card, c, 1) - sub_82F998C0(card, c)), i.e. its training (TRNG, the
//        card record's signed bytes +768+c) as the card shows it
//   +72  one signed boost byte per rating (36 for a skater, 28 for a goalie), copied from the
//        card record +97: the builder adds each to the player's roster rating (capped at
//        63 = 99) for the game.
// The +72 bytes come in as 0 and nothing turns +52 into them, so a trained player played as
// if untrained. Here each category boost goes onto that category's ratings first, the same
// ratings the card's category is made of (tools/content/hut_cards.py SKATER_GROUPS / GOALIE_GROUPS).
// The rating slots are the game's own order, alphabetical (matched against the roster for a
// skater and a goalie on the test rig, 2026-11-28):
//   skater  1 acceleration 2 aggression 3 agility 4 balance 5 body checking 6 defensive
//           awareness 7 deking 8 discipline 9 durability 10 endurance 11 faceoffs 12 fighting
//           skill 13 hand-eye 14 offensive awareness 15 passing 16 poise 17 puck control
//           18 shot blocking 19 slap accuracy 20 slap power 21 speed 22 stick checking
//           23 strength 24 wrist accuracy 25 wrist power
//   goalie  1 aggression 2 agility 3 angles 4 breakaway 5 durability 6 endurance 7 five hole
//           8 glove high 9 glove low 10 passing 11 poise 12 poke check 13 puck playing
//           14 rebound control 15 shot recovery 16 speed 17 stick high 18 stick low 19 vision
// Both copies of an online HUT game build both clubs from the same card data, so they agree.
#include <algorithm>
#include <cstdint>
#include <initializer_list>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

namespace {
constexpr uint32_t kEntries = 20, kEntrySize = 120, kPosition = 16, kCategories = 52, kBoosts = 72;
constexpr uint32_t kGoalie = 5;
constexpr int kMaxBoost = 63;

using Group = std::initializer_list<int>;
const Group kSkater[5] = {
    {1, 3, 4, 21, 10},   // skating: acceleration, agility, balance, speed, endurance
    {19, 20, 24, 25},    // shooting: slap and wrist accuracy and power
    {7, 13, 15, 17},     // hands: deking, hand-eye, passing, puck control
    {5, 23, 2, 9},       // checking: body checking, strength, aggression, durability
    {6, 18, 22, 11},     // defence: awareness, shot blocking, stick checking, faceoffs
};
const Group kGoalieGroups[5] = {
    {8, 9},              // glove high and low
    {17, 18},            // stick high and low
    {7, 3, 4},           // five hole, angles, breakaway
    {14, 15, 12},        // rebound control, shot recovery, poke check
    {19, 11, 2, 16},     // vision, poise, agility, speed
};

void ApplyCategoryBoosts(uint8_t* base, uint32_t entries) {
  for (uint32_t k = 0; k < kEntries; ++k) {
    const uint32_t e = entries + k * kEntrySize;
    if (REX_LOAD_U32(e) == 0) continue;
    const auto* groups = REX_LOAD_U32(e + kPosition) == kGoalie ? kGoalieGroups : kSkater;
    int b[5];
    for (int c = 0; c < 5; ++c) b[c] = static_cast<int32_t>(REX_LOAD_U32(e + kCategories + 4 * c));
    if (b[0] || b[1] || b[2] || b[3] || b[4])
      REXLOG_INFO("[hut] player {} plays with category boosts {} {} {} {} {}", REX_LOAD_U32(e), b[0], b[1], b[2],
                  b[3], b[4]);
    for (int c = 0; c < 5; ++c) {
      const int boost = b[c];
      if (boost == 0) continue;
      for (const int rating : groups[c]) {
        const uint32_t at = e + kBoosts + rating;
        const int v = std::clamp(static_cast<int8_t>(REX_LOAD_U8(at)) + boost, -kMaxBoost, kMaxBoost);
        REX_STORE_U8(at, static_cast<uint8_t>(static_cast<int8_t>(v)));
      }
    }
  }
}
}  // namespace

REX_EXTERN(__imp__sub_82F82668);

extern "C" REX_FUNC(sub_82F82668) {
  if (ctx.r5.u32) ApplyCategoryBoosts(base, ctx.r5.u32);
  __imp__sub_82F82668(ctx, base);
}
