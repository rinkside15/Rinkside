// HUT: the starting goalie is the one the club's lines start.
//
// Before a HUT game sub_82FCF050(manager) rolls the manager's +6816 byte, "the backup starts":
// 0 when two checks pass (sub_8297CAE8 / sub_8297CAF8), else rand() % 100 < a config value
// (+1000 of the object behind vtable +488 of *0x83BFDB70). With it set, sub_82FCB168 swaps
// the club's 20 squad entries 18 and 19 (the goalies) as it hands them to the team builder
// (sub_82F82FA8 -> sub_82F82DE0 -> sub_82F82668), and sub_82FCB220 / sub_82FCC0E8 /
// sub_82FCAC08 follow it. The lineup's goalie line (squad LINE 50 / 51) is not swapped, so
// it then names the backup: Starting Lineups and the game start him, while My Team and Edit
// Lines show the starter the player picked. Here the roll came up every game (4 of 4 on the
// test rig, with either goalie in either slot), so the backup always played.
//
// The flag stays 0: the club's own starter starts every game. (Swapping a goalie in is still
// up to the player, in Edit Lines.)

#include <cstdint>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>

REX_EXTERN(__imp__sub_82FCF050);

extern "C" REX_FUNC(sub_82FCF050) {
  constexpr uint32_t kBackupStarts = 6816;
  const uint32_t manager = ctx.r3.u32;
  __imp__sub_82FCF050(ctx, base);
  if (!manager || REX_LOAD_U8(manager + kBackupStarts) == 0) return;
  REX_STORE_U8(manager + kBackupStarts, 0);
  REXLOG_INFO("[hut] the backup goalie roll came up: the club's starter starts anyway");
}
