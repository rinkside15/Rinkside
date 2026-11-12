# EASHL 3 on 3

A Team Play session made in the EASHL lobby with OTP Club Rules on can be made with **Format: 3 vs 3**: three
skaters and a goalie a side, 8 players at most, C, D and one wing (left or right), played outdoors with the
EASHL center ice.

## The parts

| Piece | Where |
|---|---|
| The **Format** row (5 vs 5 / 3 vs 3, the game's setting "Skaters" 5 / 3) in Create Game Session, right under OTP Club Rules; shown, changeable and sent as the game's `Skaters` attribute only while Club Rules is on (off: hidden, back to 5). It is the online setting 20 (EA SPORTS Arena's tournament id, unused since Arena is gone), as Ejections is setting 21. | `src/online/session_settings.cpp` (`DefineSkaters`, `ShowSkaters`) |
| Its texts (TXT_SKATERS, TXT_SKATERS_HELP, TXT_SKATERS_5, TXT_SKATERS_3) | `tools/roster_default.py` (`EJECTION_TEXTS`) |
| Every copy decides from the joined Blaze game's attributes (OSDK_gameMode 3, ClubRules "1", Skaters "3") | `src/online/match_rules.cpp` -> `SetThreeOnThreeSession` |
| 8 players at most: Skaters 3 sets Max Number of Players to 8, so the game makes an 8-player session and each side holds 4 (NHLOTPSession's mMaxUsersPerGroup is half the game's size); the server also refuses a 9th join (`ServerGame.PlayerCapacity`) | `src/online/session_settings.cpp` (`ShowSkaters`), `tools/blazeserver/ServerGame.cs`, `GameManager.IsThreeOnThree` |
| Positions: G, C, LD (the D) and LW or RW, never RD (NHLOTPUser's C 0, RW 1, LW 2, RD 3, LD 4, G 5); a wing is taken when a teammate holds the other one. Team Play's `IsPositionAvailableByCache` (Side Select's and Position Lock's rows and the arbitrator's check) asks the native `ION_GameSetup.IsSelectPlayNowOnBoot()`, which answers "3 on 3 session" (the game itself only reads it at boot) | `tools/ui_patch.py` (`three_on_three_positions`), `src/online/three_on_three.cpp` |
| The strength: the NHL's 3 on 3 overtime, the whole game: three each, a penalty gives the other team a skater (4 on 3, 5 on 3), a penalty that ends goes back to 3 on 3 plus what the penalties still give at the next faceoff or line change; each period starts 3 on 3 | `src/overtime.cpp` (`sub_833C25B8`), `src/online/three_on_three.cpp` |

## How the engine counts skaters

The game state (0x83C87508) keeps each team's skaters on the ice at +444 / +448 (getter `sub_83381AE8`, setter
`sub_83381B00` -> `sub_83403400`). Everything on the ice follows it: faceoff lineups, line changes, the AI
(`MyTeamHas3SkatersOnIce`), the strength banner. Its writers: `sub_83311BA8` (5 and 5 at a game's or a period's
start), `sub_83311140` (a penalty), `sub_8330BEA0` (a penalty over), `sub_8331B508` (overtime strength). Rig:
writing 3 and 3 there in a Play Now game made the next faceoff a 3 on 3.

## Dev

- `NHL_3V3=1` forces 3 on 3 in any mode (offline Play Now to test the strength).
- `NHL_SESSION_TRACE=1` logs the session settings' rows and flags.
