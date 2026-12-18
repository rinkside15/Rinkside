#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/types.h>
#include "generated/default/nhllegacy_init.h"


// --- EASHL and HUT Seasons with fewer items --------------------------------------------
// The Online Seasons hubs add their items through sub_82C43360(menu, label, id, enabled):
// EASHL's (sub_831855A8) Play Game, Playoffs, Leaderboards (id 2) and Trophies; Hockey
// Ultimate Team's (sub_83185758) Play Game (0), Playoffs (1), My Team (2), Leaderboards (3)
// and Trophies (4). RinkSide keeps club standings on its website, so EASHL leaves out
// Leaderboards; HUT keeps Play Game, My Team and Leaderboards (its divisions count, the
// server ranks clubs by them: StatsComponent's HUT board) and leaves out Playoffs and
// Trophies, which the server has none of. The others keep their ids, which the menus'
// selection handlers go by.
namespace {
enum class SeasonsMenu { None, Eashl, Hut };
thread_local SeasonsMenu g_seasons_menu = SeasonsMenu::None;
}
REX_EXTERN(__imp__sub_831855A8);
REX_EXTERN(__imp__sub_83185758);
REX_EXTERN(__imp__sub_82C43360);
extern "C" REX_FUNC(sub_831855A8) {
  g_seasons_menu = SeasonsMenu::Eashl;
  __imp__sub_831855A8(ctx, base);
  g_seasons_menu = SeasonsMenu::None;
}
extern "C" REX_FUNC(sub_83185758) {
  g_seasons_menu = SeasonsMenu::Hut;
  __imp__sub_83185758(ctx, base);
  g_seasons_menu = SeasonsMenu::None;
}
extern "C" REX_FUNC(sub_82C43360) {
  const uint32_t id = ctx.r5.u32;
  if (g_seasons_menu == SeasonsMenu::Eashl && id == 2) return;
  if (g_seasons_menu == SeasonsMenu::Hut && id != 0 && id != 2 && id != 3) return;
  __imp__sub_82C43360(ctx, base);
}
