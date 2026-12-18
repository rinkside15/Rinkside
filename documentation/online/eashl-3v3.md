# EASHL 3 on 3

A Team Play session made in the EASHL lobby with OTP Club Rules on can be made with **Format: 3 vs 3**: three
skaters and a goalie a side, 8 players at most, C, one D (left or right) and one wing (left or right), played outdoors with the
EASHL center ice.

## Live format changes

In a standard Club Rules lobby on the updated Rust Blaze server, the host opens Lobby setup
with Back / Select (F6 on keyboard) at Side Select. Move left or right, then apply or cancel.
Going to 3v3 returns all players to the middle, including ready players. Going to 5v5 preserves
the picks. Period length and other session settings stay as created. The board shows the format
and player count. A taken wing or defense position marks its counterpart unavailable in 3v3.

The screen patch in `online/client/lobby/coop_versus_assets.inc` listens for a change of the joined game's
Skaters value using the same native query as the position check. The screen clears a ready
player's position through the arbitrator before returning them to the middle. Session settings
are never driven by simulated direction presses. The server reserves room to expand a standard
8-player session. The browser and join checks still cap 3v3 at eight. Other server versions
do not expose the host control.

## The parts

| Piece | Where |
|---|---|
| The **Format** row (5 vs 5 / 3 vs 3, the game's setting "Skaters" 5 / 3) in Create Game Session, right under OTP Club Rules; shown, changeable and sent as the game's `Skaters` attribute only while Club Rules is on (off: hidden, back to 5). It is the online setting 20 (EA SPORTS Arena's tournament id, unused since Arena is gone), as Ejections is setting 21. | `online/client/lobby/session_settings.cpp` (`DefineSkaters`, `ShowSkaters`) |
| Its texts (TXT_SKATERS, TXT_SKATERS_HELP, TXT_SKATERS_5, TXT_SKATERS_3) | `tools/content/roster_default.py` (`EJECTION_TEXTS`) |
| Every copy decides from the joined Blaze game's attributes (OSDK_gameMode 3, ClubRules "1", Skaters "3") | `online/client/match/match_rules.cpp` -> `SetThreeOnThreeSession` |
| 8 players at most: Skaters 3 sets Max Number of Players to 8, so the game makes an 8-player session and each side holds 4 (NHLOTPSession's mMaxUsersPerGroup is half the game's size); the server also refuses a 9th join (`ServerGame.PlayerCapacity`) | `online/client/lobby/session_settings.cpp` (`ShowSkaters`), `online/blazeserver/ServerGame.cs`, `GameManager.IsThreeOnThree` |
| Positions: G, C, LD or RD and LW or RW (NHLOTPUser's C 0, RW 1, LW 2, RD 3, LD 4, G 5); a wing is taken when a teammate holds the other one, and a D when a teammate holds the other D (until 2026-12 RD was never offered). Team Play's `IsPositionAvailableByCache` (Side Select's and Position Lock's rows and the arbitrator's check) asks the native `ION_GameSetup.IsSelectPlayNowOnBoot()`, which in any Team Play game answers "3 on 3 session" (the game's own value, a profile setting read at boot, is on for many players and gave 5 on 5 sessions 3 on 3 positions). The side select empties the row a player's cursor leaves (in 3 on 3 a wing reads taken while a teammate holds the other one, which left the player in two rows) | `tools/content/ui_patch.py` (`three_on_three_positions`), `online/client/lobby/three_on_three.cpp` |
| The strength: three a side the whole game, and a penalty takes the penalized team's skater off with no one in their place (3 on 2, then 3 on 1, then 3 on 0; 2 on 2 when both sides are short), so no CPU skater ever joins the ice. A penalty a team takes with no skater left waits until one of its penalties ends (the game's stacked penalties). A penalty that ends (its time or a power-play goal) gives the skater back, at most 3. At every faceoff and line change the strength is set again from the penalty box, so a period starts 3 on 3 or with the penalties that carry over | `offline/gameplay/overtime.cpp` (`SetBoxStrength`, `sub_83311140`, `sub_8330BEA0`, `sub_83384D08`, `sub_833C25B8`), `online/client/lobby/three_on_three.cpp` |
| Who skates: only even-strength lines (never the game's 4- and 5-man power-play / penalty-kill units), and of each line only C, the D a human holds (else LD) and the wing a human holds (else LW), less anyone in the box, at most the team's strength; every other spot stays empty, so no bench CPU replaces a penalized player. At 3 on 0 the team plays its goalie alone and the other side takes the faceoff uncontested | `offline/gameplay/overtime.cpp` (`KeepSlots`, `sub_833CCE18`, `sub_833CC3E0`, `sub_833C25B8`) |
| The rink: the Winter Classic's outdoor stadium (700) with the EASHL center ice (510). Its frost is drawn only where an ice piece's decal is opaque, so the ad pieces' see-through ads and the center ice's corners showed as clean white rectangles; in 3 on 3 every ad slot takes the blank ad (id 0) and the blank ads and centerlogo_510 are served opaque, laid onto the ice white (only while a 3 on 3 game is on: other games read them as shipped). Check: `scripts/e2e/rink_shots.ps1 -ThreeOnThree` (sheet.png) | `online/client/lobby/three_on_three.cpp` (`sub_836110E8`, `sub_8369D298`), `offline/mods/loose_tree_device.cpp` (`kOutdoorIceDecals`), `shared/frontend/branding_assets.cpp` (`OntoOutdoorIce`) |
| The scorebug banner shows the real strength: "3-ON-2 PP", "3-ON-1 PP", "3-ON-0 PP" (the game only has 5-ON-4 / 5-ON-3 / 4-ON-3 texts) | `offline/gameplay/overtime.cpp` (`sub_829B3BB8`) |

## How the engine counts skaters

The game state (0x83C87508) keeps each team's skaters on the ice at +444 / +448 (getter `sub_83381AE8`, setter
`sub_83381B00` -> `sub_83403400`). Everything on the ice follows it: faceoff lineups, line changes, the AI
(`MyTeamHas3SkatersOnIce`), the strength banner. Its writers: `sub_83311BA8` (5 and 5 at a game's or a period's
start), `sub_83311140` (a penalty), `sub_8330BEA0` (a penalty over), `sub_8331B508` (overtime strength). Rig:
writing 3 and 3 there in a Play Now game made the next faceoff a 3 on 3.

The penalty box is `sub_833FBE90` (game state + 504): per team 20 roster slots of 4 penalties x 12 bytes at
+148 + (team * 20 + slot) * 48 (+1 counts toward the strength, +2 in the box, +3 place in the team's queue of
stacked penalties, 0 = being served, +4 time left), +2171 + team the team's stacked count, +2168 the penalties
called and not yet in the box (`sub_83310128`, put in the box at the stoppage by `sub_83324440`).

## Dev

- `NHL_3V3=1` forces 3 on 3 in any mode (offline Play Now to test the strength).
- `NHL_3V3_TEST_PENALTIES=0,0,1,...` calls a minor on that team (0 home, 1 away) at each of the next stoppages,
  at most one every 20 s (with `NHL_3V3=1` in Play Now: 3 on 2, 3 on 1, 3 on 0, a stacked penalty, 2 on 2).
- `NHL_3V3_TEST_GAP=<ticks>` the shortest gap between those (default 1200); `NHL_3V3_TRACE=1` logs each line kept and the banner.
- `NHL_SESSION_TRACE=1` logs the session settings' rows and flags.
- `scripts/e2e/winter_rink_test.ps1 -Open`: the before/after test, two 3 on 3 matches (fix off with `NHL_3V3_OUTDOOR_ICE=0`, then on) and
  `out/bench/winter-rink-test/before_after.png` side by side; it fails unless only the second run laid the decals.
- `scripts/e2e/rink_shots.ps1 -ThreeOnThree` plays a 3 on 3 Play Now match and saves rink shots as a contact sheet;
  `-Diag "a;b"` steps `NHL_VK_DIAG_FILE` draw skips (by texture size or address) between shots to find which draws paint
  something in one match.
