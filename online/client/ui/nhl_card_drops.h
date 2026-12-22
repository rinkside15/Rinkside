// The card backgrounds redeemed at random in the launcher, one for every five EASHL games
// (kBackgrounds in nhl_scorer_backgrounds.cpp lists them as Stat::kRandom). Playful scenes, one function each:
// creatures and food in nhl_card_drops_critters.cpp, places and toys in nhl_card_drops_worlds.cpp.
// tools/content/card_previews draws them all (and the launcher's pictures of them).
#pragma once

#include "online/client/ui/nhl_scorer_backgrounds.h"

namespace nhl::ui::scorer_backgrounds {

void DuckPond(const Canvas& c);
void SharkWeek(const Canvas& c);
void SpaceCat(const Canvas& c);
void PenguinSlide(const Canvas& c);
void AngryGoose(const Canvas& c);
void OctoToss(const Canvas& c);
void CapybaraSpa(const Canvas& c);
void DinoSkate(const Canvas& c);
void JellyfishDrift(const Canvas& c);
void CrabRave(const Canvas& c);
void KoiPond(const Canvas& c);
void TrashPanda(const Canvas& c);
void YetiSighting(const Canvas& c);
void PizzaParty(const Canvas& c);
void DonutShop(const Canvas& c);
void RamenNight(const Canvas& c);
void SushiTrain(const Canvas& c);
void MovieNight(const Canvas& c);
void MapleStack(const Canvas& c);

void BeamMeUp(const Canvas& c);
void PotionLab(const Canvas& c);
void GhostParty(const Canvas& c);
void DiscoFever(const Canvas& c);
void KaijuAttack(const Canvas& c);
void PixelQuest(const Canvas& c);
void Pinball(const Canvas& c);
void ClawMachine(const Canvas& c);
void BubbleHockey(const Canvas& c);
void LavaLamp(const Canvas& c);
void Mixtape(const Canvas& c);
void FlyingToast(const Canvas& c);
void Screensaver(const Canvas& c);
void CherryBlossom(const Canvas& c);
void Campfire(const Canvas& c);
void Thunderstorm(const Canvas& c);
void GreatWave(const Canvas& c);
void SnowGlobe(const Canvas& c);
void HotAirBalloons(const Canvas& c);
void ComicPow(const Canvas& c);
void ChalkTalk(const Canvas& c);

}  // namespace nhl::ui::scorer_backgrounds
