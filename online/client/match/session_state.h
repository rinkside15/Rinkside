#pragma once

namespace nhl::online::detail {
// Match and roster hooks need the original sequentially consistent session check.
bool MatchActive();
void MainMenuOpened();
}  // namespace nhl::online::detail
