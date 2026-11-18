# Offline Season, Be a GM and Be a Pro with 32 teams

Offline leagues (Season, Be a GM, Be a Pro / Live the Life) have the 32 NHL teams of 2026-27 (Utah in the
Central, Seattle and Vegas in the Pacific), the real 2026-27 calendar (84 games a team), Seattle's and Vegas's
farm clubs (Coachella Valley, Henderson) in a 32-club AHL with its real calendar. It is the same machinery as
GM Connected's 32 teams (docs/gmc-32-teams.md), switched on for offline leagues by the roster.

## The parts

- **Roster** (`tools/bagm32_roster.py`, run on the roster pack's `_mods/db` after `tools/gmc32_db.py`):
  - `nhlschedule` / `favoriteteamschedule`: the 1,344 games of 2026-27 (Puck Peak's data pack, trimmed to 84 a
    team as its `ALL_PATCH` calendar, without the All-Star row); `nhlfutureschedule` (every later season's
    calendar): the same a week later (the game's new year is 11 September; season 2's preseason has to start
    after it, Puck Peak's `FUTURE_DAYS`);
  - Utah, Seattle and Vegas in their divisions;
  - Seattle's and Vegas's players under contract with their team's rights (the roster had them unsigned, and a
    league's first day takes unsigned players off their teams). A right is team + 1, so Vegas's is 32: the bio's
    `proteam` gets six bits (also in `db/nhlng-meta.xml`);
  - Coachella Valley (slot 234) and Henderson (235): switched on, in the AHL's Pacific, with their parent's look
    (the game has no art of theirs), 20 players each on two-way deals with the parent's rights (the deepest AHL
    clubs' spare players, then free agents), lines dealt as a full team's;
  - the AHL's 2026-27 divisions and calendar of 32 clubs (`ahlschedule`, 1,152 games, teams by farm place);
  - `db/nhlng-meta.xml`: `leaguestates.value` 32 bits (a Season keeps its human teams as one bit per team: Vegas
    is bit 31), `proteam` six bits, the calendars' room;
  - `db/teams32.txt`: the marker the game reads (`src/loose_tree_device.cpp` -> `nhl_gmc32_roster`).
- **Game** (`src/online/gmc32.cpp`, `tools/gmc32_sites.py` `STAGE_OFFLINE` and the shared stages):
  - with the marker, a front end series other than GM Connected's turns the 32-team mode on with
    `nhl_gmc32_offline` = 1 (the roster's slots: the farm list's Coachella Valley / Henderson are 234 / 235,
    GM Connected's are keys 62 / 63; the draft order by standings is GM Connected's only);
  - stage S: the roster rooms of `nhlschedule` / `nhlfutureschedule` (data at 0x82057574 / 0x8205757C, set by
    0x82A07E58) are 1,345 rows with the marker, the game's 1,291 without;
  - stage I: a league's season calendar buffer (0x82B3B028) holds 1,464 games (the season and the preseason).

## Leagues made before

(see below, filled in with the tests)

## Not done

- The All-Star game: a 32-team league has none.
- The salary cap stays the game's (Puck Peak's stage X sets the real 2026-27 cap for its real-dollar contracts;
  this roster's contracts are on the game's scale).
- The year shown stays the game's (2015-16 calendar years).
