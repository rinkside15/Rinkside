// The card backgrounds that are painted pictures: every one in kBackgrounds (nhl_scorer_backgrounds.cpp) but Piracy
// Screen. The art is shared/assets/card-art/<id>.jpg, made by tools/content/card_art; the code only moves its layers
// (nhl_card_art.cpp) and never draws the subject.
#pragma once

#include "online/client/ui/nhl_scorer_backgrounds.h"

namespace nhl::ui::scorer_backgrounds {

// One background's picture as textures, each 4:1 and lined up with the others: the scene behind (opaque), its hero
// cut out, and the scene again under another light (lightning). hero and lit are 0 when the picture has none; back is
// 0 while it isn't loaded. dark and light are the picture's own colours, for the card round it.
struct Art {
  ImTextureID back{}, hero{}, lit{};
  uint32_t dark = 0x0A0C14, light = 0x8090A0;
};
// `height`: how high the picture will be drawn, in pixels (it picks the size that stays sharp without shimmering).
// Decoded the first time it is asked for, one a frame. UI thread only.
Art ArtOf(const char* id, float height);

void Classic(const Canvas& c);
void FrozenPond(const Canvas& c);
void RetroArcade(const Canvas& c);
void Neon(const Canvas& c);
void Zamboni(const Canvas& c);
void Broadcast(const Canvas& c);
void TournamentChampion(const Canvas& c);
void FrutigerAero(const Canvas& c);
void FrutigerMetro(const Canvas& c);
void Y2kChrome(const Canvas& c);
void Vaporwave(const Canvas& c);
void NorthernLights(const Canvas& c);
void GoalLight(const Canvas& c);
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
