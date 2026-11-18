# Offline Season, Be a GM and Be a Pro with 32 teams

Offline leagues (Season, Be a GM, Be a Pro / Live the Life) have the 32 NHL teams of 2026-27 (Utah in the
Central, Seattle and Vegas in the Pacific), the real 2026-27 calendar (84 games a team), and an AHL of 32 clubs
with its real 2026-27 calendar (72 games a club), Coachella Valley (Seattle's farm club) and Henderson (Vegas's)
among them. It is GM Connected's 32-team code (docs/gmc-32-teams.md, tools/gmc32_sites.py) switched on for offline
leagues by the roster, plus the offline-only parts of the Puck Peak Legacy Updater's PS3 game patch
(github.com/MatusRiedl, MIT, `legacy_roster/gamepatch.py`).

## The roster (`tools/bagm32_roster.py`)

Run on the roster pack's `_mods/db` after `tools/gmc32_db.py`:

- `nhlschedule` / `favoriteteamschedule`: the 1,344 games of 2026-27 (Puck Peak's data pack, trimmed to 84 a team
  as its `ALL_PATCH` calendar, no All-Star row); `nhlfutureschedule` (every later season's calendar): the same a
  week later (the game's new year is 11 September; season 2's preseason has to start after it, Puck Peak's
  `FUTURE_DAYS`). Their room is 1,345 rows.
- Utah, Seattle and Vegas in their 2026-27 divisions.
- Seattle's and Vegas's players under contract with their team's rights (the roster had them unsigned, and a
  league's first day takes unsigned players off their teams). A right is team + 1, so Vegas's is 32: the roster's
  `exhibitionplayerbiotable.proteam` gets six bits (in `db/nhlng.db` and `db/nhlng-meta.xml`).
- Coachella Valley (slot 234) and Henderson (235): switched on, in the AHL's Pacific, their parent club's look
  (the game has no art of theirs), 20 players each (the deepest AHL clubs' spare players, then free agents), on
  two-way deals with the parent's rights; their lines are dealt as a full NHL team's.
- The AHL clubs in their 2026-27 divisions, the AHL's 2026-27 calendar of 32 clubs (`ahlschedule`, 1,152 games,
  teams by farm place: slot - 32, Coachella Valley 30, Henderson 31).
- `db/teams32.txt`: the marker the game reads (`src/loose_tree_device.cpp` -> `nhl_gmc32_roster`). Without it
  (the launcher's classic 2014-15 rosters) every offline league keeps the game's 30 teams.
- The league tables keep their layout: a saved league is read with them. (Puck Peak widens
  `leaguestates.value` to 32 bits for Vegas's human-team bit; here every saved Be a GM then loaded as the
  "4030-4031" season. The bit is rebuilt by the game instead, below.)

## The game

- Mode (`src/online/gmc32.cpp`): with the marker, the front end's series of an offline mode turns the 32-team
  mode on (`nhl_gmc32_offline` = 1: the roster's slots, not GM Connected's keys). A league loaded from a save
  rebuilds its teams from its own state 20 (`sub_82B1B9D8`): 30 NHL teams there turns the mode off again, so a
  league saved before plays on with 30 teams.
- Stage S: the roster rooms of the two calendars (read-only data, 0x820574E0, set by 0x82A07E58): 1,345 rows
  with the marker. Stage I: a league's season calendar buffer (0x82B3B028) holds 1,464 games.
- Farm league (stages C / L / M): the farm list holds slots 32-61, 234, 235 (keys 32-63); a team's farm key is
  its farm club's slot (the game's slot - 2 put every AHL roster two clubs down), Seattle's 62 and Vegas's 63; a
  farm club's players get their club's key from its slot; farm key / place conversions are 32 apart; the 32
  NHL team records of a league load (0x82B4A540).
- Stage W: "which team is this player on" looks through keys 0-63 (Coachella Valley's and Henderson's players
  were on no team: their shootouts had no shooters and a Be a Pro career of theirs had no team).
- Stage R: the next season's calendar (0x82B218E0) has room for 32 teams here. A league saved with 30 teams drops
  the 32-team calendar's Seattle / Vegas games (`nhl_bagm32_calendar`): it plays its 30 teams' games of 2026-27.
- Guards (`src/online/bagm32.cpp`): a simulated shootout side without shooters gets its players 0-17 (as the game
  does for a team without a shootout order); a simulated event of a side with no skater at a position is left
  out. Both kept advances from hanging.
- Vegas's human-team bit: a league keeps its human teams as a bit per key in a 31-bit state; when that reads 0
  and the player's team is Vegas, its bit is put back.

## Not done

- No All-Star game in a 32-team league: its teams would come from Seattle's and Vegas's slots.
- The salary cap stays the game's (Puck Peak's stage X sets the real 2026-27 cap for real-dollar contracts; this
  roster's contracts are on the game's scale). The years shown stay 2015-16 (as in GM Connected).
- Team Select, before a league is made, shows Seattle's and Vegas's AHL affiliate as "Free Agents": the roster's
  affiliate field cannot hold 234 / 235. In the league they have Coachella Valley and Henderson.
- At a league's start the game takes the NHL rights of AHL players who were not cut from the NHL roster (as in
  the 30-team game: San Diego keeps 4 of Anaheim's 12), so Seattle's and Vegas's "In the System" starts empty.
- Saved rosters (Roster Management saves) made before do not load: the calendar rows and the rights field
  changed the roster save's layout.
