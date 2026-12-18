// HUT: a new club's logo and home/away jerseys are its owner's favourite team's, as in EA's
// HUT ("Starter Pack includes favorite team logo, home/away jerseys"). The create-club screen
// shows that team (ION_Profile.GetFavouriteTeamID) but nothing tells the server: createPack
// (CardHouse command 401) goes out with DCID 0. Here every createPack request whose DCID is 0
// carries kFavoriteTag | team, and the server (CardHouseComponent.CreatePackAsync) gives a club
// that owns no logo that team's logo and jerseys, active.
//
// createPack's RPC stub sub_82FA53A8 takes the request in r5: +0x10 PTYP, +0x14 DCID,
// +0x18 CLNT (TDF member records at 0x83A62F90). The favourite is the native profile's
// byte setting 28 (profile at *0x83BD3074, the byte at +0x7D0; sub_829F9E18 reads it):
// a team id, Anaheim 0 .. 29, with Seattle and Vegas (30, 31) kept by
// shared/frontend/favorite_schedule.cpp (ExtraFavorite) since the game has no slot for them.
#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "shared/frontend/favorite_schedule.h"

namespace {
constexpr uint32_t kProfile = 0x83BD3074, kFavoriteByte = 0x7D0;
constexpr uint32_t kPackType = 0x10, kCardDbId = 0x14;
constexpr uint32_t kFavoriteTag = 0x7F000000;  // online/zamboni/ZamboniUltimateTeam HutFavoriteTeam.Tag
constexpr int kTeams = 32;

int FavoriteTeam(uint8_t* base) {
  const int extra = nhl::schedule::ExtraFavorite();
  if (extra >= 0) return extra;
  const uint32_t profile = REX_LOAD_U32(kProfile);
  if (!profile) return -1;
  return static_cast<int8_t>(REX_LOAD_U8(profile + kFavoriteByte));
}
}  // namespace

REX_EXTERN(__imp__sub_82FA53A8);

extern "C" REX_FUNC(sub_82FA53A8) {
  const uint32_t request = ctx.r5.u32;
  if (request && REX_LOAD_U32(request + kCardDbId) == 0) {
    const int team = FavoriteTeam(base);
    if (team >= 0 && team < kTeams) {
      REX_STORE_U32(request + kCardDbId, kFavoriteTag | static_cast<uint32_t>(team));
      REXLOG_INFO("[hut] createPack type {} with favourite team {}", REX_LOAD_U32(request + kPackType), team);
    }
  }
  __imp__sub_82FA53A8(ctx, base);
}
