// Shootouts and penalty shots: the shootout camera follows the shooter instead of
// swinging into the crowd.
//
// The gameplay shootout cameras (Camera_GameplayShootout1/2/3, ctors sub_834467E0 /
// sub_83447178 / sub_83447AC8, per-frame updates sub_834469B0 / sub_83447300 /
// sub_83447C50; the Medium, Classic, Through-the-boards, Ice and Low presets) frame
// the player sub_83431398() returns (the shooter) and mirror his position along the
// rink when byte +833 of the camera state [0x83C9152C] is set. sub_834665C0 refreshes
// that byte every frame from the game's end orientation (vcall +328 = sub_83463040,
// game byte +458).
//
// The orientation is the end the shooter attacks: his team (0 for a home skater,
// player 0..19; 1 for an away skater, 20..39), flipped when the teams have swapped
// ends, which game state byte 0x83C87508 +424 says (sub_833FB6D8; set at the opening
// faceoff from a coin toss and the period's parity, sub_8331F5D0, and toggled at each
// period change). In Training and Online Shootout it is 0, so there it is the team.
// Online the game's own value was wrong (on one copy it stayed 0 for both teams, on
// the other it flipped back and forth during an attempt; the threads racing in the
// camera director, shared/gameplay/camera_director_lock.cpp, are one cause). With the wrong value
// the camera mirrors the shooter, so as he skates one way it pans the other, off the
// ice into the boards and stands.
//
// So while a shootout camera updates, +833 is set to the shooter's attacked end and
// put back afterwards; nothing else sees it changed. An earlier version used the team
// alone, which mirrored every shootout and penalty shot played with the ends swapped
// (half the games after overtime, every second period).
// NHL_SO_CAM_ORIG=1 keeps the game's value (for comparison).

#include <cstdint>
#include <cstdlib>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

#include "generated/default/nhllegacy_init.h"

REX_EXTERN(__imp__sub_834469B0);
REX_EXTERN(__imp__sub_83447300);
REX_EXTERN(__imp__sub_83447C50);

void CamProbeSeenShootout(int which);  // shared/diagnostics/camera_probe.cpp

namespace {

constexpr uint32_t kCameraState = 0x83C9152C;  // pointer to the camera state
constexpr uint32_t kMirror = 833;              // state byte: mirror the target along the rink
constexpr int kTeamSize = 20, kSkaters = 2 * kTeamSize;
constexpr uint32_t kGameState = 0x83C87508;    // game state ("AD")
constexpr uint32_t kEndsSwapped = 424;         // byte: the teams play at the other ends

// The shooter's team (0 home, 1 away), or -1 when no skater is framed.
int ShooterTeam(PPCContext& ctx, uint8_t* base) {
  PPCContext c = ctx;
  sub_83431398(c, base);
  const int shooter = c.r3.s32;
  if (shooter < 0 || shooter >= kSkaters) return -1;
  return shooter / kTeamSize;
}

template <void (*Update)(PPCContext&, uint8_t*), int kWhich>
void UpdateFacingShooter(PPCContext& ctx, uint8_t* base) {
  CamProbeSeenShootout(kWhich);
  static const bool original = std::getenv("NHL_SO_CAM_ORIG") != nullptr;
  const uint32_t state = REX_LOAD_U32(kCameraState);
  const int team = original || !state ? -1 : ShooterTeam(ctx, base);
  if (team < 0) return Update(ctx, base);
  const uint8_t swapped = REX_LOAD_U8(kGameState + kEndsSwapped) != 0;
  const uint8_t end = uint8_t(team) ^ swapped;
  const uint8_t game = REX_LOAD_U8(state + kMirror);
  if (game != end) {
    static int logged = 0;
    if (logged < 8) {
      ++logged;
      REXLOG_INFO("[shootout-camera] end orientation {} -> {} (shooter's team {}, ends swapped {})", game, end, team,
                  swapped);
    }
  }
  REX_STORE_U8(state + kMirror, end);
  Update(ctx, base);
  REX_STORE_U8(state + kMirror, game);
}

}  // namespace

extern "C" REX_FUNC(sub_834469B0) { UpdateFacingShooter<__imp__sub_834469B0, 0>(ctx, base); }
extern "C" REX_FUNC(sub_83447300) { UpdateFacingShooter<__imp__sub_83447300, 1>(ctx, base); }
extern "C" REX_FUNC(sub_83447C50) { UpdateFacingShooter<__imp__sub_83447C50, 2>(ctx, base); }
