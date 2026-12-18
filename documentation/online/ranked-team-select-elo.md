# Ranked versus team-select Elo

Both team-select name fields prefer `gamertag [ELO: 1000]` from the server's
`RS_displayName` player attribute. `GetName()` and account/persona/replicated
player names remain unchanged for invitations, identity and result reporting.

The Blaze server requests the current integer rating from its configured
`MatchServerUrl` (`GET /api/players/<escaped gamertag>`) before publishing a
ranked versus player. This applies only when `GameSettings.Ranked` is set and
`OSDK_gameMode` is `1`. Responses must identify the requested account. The lookup
has a two-second timeout; failure, missing configuration or missing rating leaves
the plain name. No rating of 1000 is manufactured when the service fails.

The label survives player attribute updates; client-provided replacements are
ignored. Team selection, matchmaking rules, physics and scoring are unchanged.

The team-select archive is "Apt Data:1:8": its loader takes no EA dictionary
opcodes, only Push (0x96) with literal records consumed in stream order. (The
first version of this patch inserted 1:7 opcodes and crashed the game when an
online team select loaded.) `_UpdateUserDisplay` is rewritten in that form in
the same 540 bytes, reusing its 81-record literal block (75 used, later records
renumbered). For each side it reads
`osdk.api.Adaptor.GetPreGame().GetServerPlayerAttributes(name)`, sets the label
to `RS_displayName` (or the plain name) and `textColor` to `RS_nameColor` when
present. Simplified from the original: both sides are always drawn (versus has
two), and an emptied side no longer resets `OPPONENT_USERNAME` (used only by the
post-game feedback popup). Confirmed with two clients (`scripts\e2e\online_test.ps1`):
"Player2 [ELO: 1400]" in All-Star purple and "Player1 [PLACEMENT 0/5]" in dev red,
and the match starts afterwards. `NHL_BRANDING_SKIP=teamselect` leaves it unpatched.
## Placement and forfeits

A player has no rank (`"rank": "Unranked"`, plain white tag) until
`PLACEMENT_GAMES` (5) ranked games are counted; their rating moves during
placement, and only placed players appear on the ranked leaderboard. The player
record carries `placement: {played, required}`, team select labels an unplaced
player `[PLACEMENT 2/5]`, and the launcher shows the progress instead of a badge.

The Blaze server notes when play starts. Online Versus is peer hosted (the Blaze
server's `VersusOnGameServer` is off), so no server sees the puck drop: play counts
from `IN_GAME` less 45 s of loading and intro (`ServerGame.PeerLoadAndIntroSeconds`;
47 s measured on the rig). A game on a dedicated game server (Team Play, or Versus with
`VersusOnGameServer` on) counts from the first sync record of the match, the puck drop. A player who leaves or drops during play is sent to
`POST /api/server/forfeit` with the real seconds played: within
`EARLY_DISCONNECT_GRACE` (30 s) the match is voided for both players; after it the
quitter loses 0-1 (rating and record) and the other player wins. The remaining
player's own end-of-match report (it marks the leaver `DISC`/`QUIT`, with the score
at the time) is not counted as a result: the forfeit decides. Forfeits use the game's UUID as match id,
so whichever of the forfeit and the games' own end-of-match result arrives first
is the one that counts.

## Gamertag tags

The match server's player record also carries `tag` (`{"color", "glow"}`, 0xRRGGBB;
glow may be null) from its rank, or from a staff/supporter role, which wins:

| Tag | Text | Glow |
|---|---|---|
| Unranked (placement) | white | none |
| Rookie / Prospect / Starter | grey-blue / mint / blue (launcher colors) | none |
| All-Star | purple | purple |
| Hall of Fame | gold | gold |
| dev | red | red |
| donator | green | green |

Roles are granted on the match server host:
`python matchserver.py --db matchserver.db --set-role <username> dev` (`donator`,
or `none` to clear). The Blaze server publishes the tag as `RS_nameColor` and
`RS_nameGlow` (decimal text) beside `RS_displayName`, with the same protection
from client-supplied values.

### Verified badge

A blue check badge beside the gamertag, granted by hand like a role and independent
of it (a dev can be verified too): `python matchserver.py --db matchserver.db
--set-verified <username> on` (`off` to take it back), or the Verified checkbox on the
admin page's Players tab (`POST /api/admin/players/<name>/verified {"verified": bool}`).
`/api/players/<name>` and `/api/online` carry `"verified"`. The game draws the badge on
the menus only, through the lobby pictures overlay (`online/client/lobby/lobby_pictures.h`): between
the player's picture and their name, wherever a menu label shows an online player's
name. It is not drawn while a match is on (pause menus included), and the on-ice
gamertags (`online/client/profile/name_tag_hooks.cpp`) never get it. End-to-end check:
`scripts\e2e\verified_badge_test.ps1 -GameRoot <game> -Dir <run dir>` (server flags, then a
menu screenshot with the overlay in `<run dir>\verified-window.png`).

The team-select names are set by `_UpdateUserDisplay`, rewritten in the same
archive with dictionary opcodes (its original behavior kept, including the
waiting label, guest counts and the `OPPONENT_USERNAME` reset). For each panel it
sets the label, `textColor` (the field's original color when there is no tag) and
`filters` (a `flash.filters.GlowFilter`, blur 8, strength 2, when there is a glow).
Only its `OPPONENT_USERNAME` Push keeps loader literals; the others are compacted.
Glow on a TextField, `GlowFilter` construction, string-to-number color coercion
and `getvariable` were confirmed in-game on the main-menu welcome banner.

## Validation

- Client build: `scripts\build\_build_vkffx_incr.bat` through the System32 cmd.exe.
- Generated assets and actual APT instruction fixtures:
  `py tools/re/test_branding_assets.py --game-root <game> --cache-root <cache>`.
- C# lookup and attribute-update fixtures (fake HTTP; no network requests):
  `tools/tests/test_ranked_player_display.ps1`. Requires .NET 8 runtime and the Visual
  Studio C# compiler; the test runner needs no SDK or NuGet restore.

A full Blaze build and live two-client ranked team-select capture were not run
in this checkout: its .NET SDK and referenced Blaze/Zamboni projects are absent.
The updated Blaze server must be built/deployed with `MatchServerUrl` configured
before live clients can receive Elo labels. The client alone falls back to names.
