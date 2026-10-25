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

The client cache patch changes `_SetUserName` in
`fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big`. It queries
`osdk.Adaptor.GetPreGame().GetServerPlayerAttributes(name)`, then uses the label
or the original string. Empty and waiting-side strings retain their fallback.
The APT loader's sequential Push literal indices are compacted after replacing
the function body; all surviving literal values and archive siblings are checked.

## Placement and forfeits

A player has no rank (`"rank": "Unranked"`, plain white tag) until
`PLACEMENT_GAMES` (5) ranked games are counted; their rating moves during
placement, and only placed players appear on the ranked leaderboard. The player
record carries `placement: {played, required}`, team select labels an unplaced
player `[PLACEMENT 2/5]`, and the launcher shows the progress instead of a badge.

The Blaze server notes when a game enters `IN_GAME`. A player who leaves or drops
during play is sent to `POST /api/server/forfeit`: within
`EARLY_DISCONNECT_GRACE` (60 s) the match is voided for both players; after it the
quitter loses 0-1 (rating and record). Forfeits use the game's UUID as match id,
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

The team-select names are set by `_UpdateUserDisplay`, rewritten in the same
archive with dictionary opcodes (its original behavior kept, including the
waiting label, guest counts and the `OPPONENT_USERNAME` reset). For each panel it
sets the label, `textColor` (the field's original color when there is no tag) and
`filters` (a `flash.filters.GlowFilter`, blur 8, strength 2, when there is a glow).
Only its `OPPONENT_USERNAME` Push keeps loader literals; the others are compacted.
Glow on a TextField, `GlowFilter` construction, string-to-number color coercion
and `getvariable` were confirmed in-game on the main-menu welcome banner.

## Validation

- Client build: `scripts\_build_vkffx_incr.bat` through the System32 cmd.exe.
- Generated assets and actual APT instruction fixtures:
  `py tools/test_branding_assets.py --game-root <game> --cache-root <cache>`.
- C# lookup and attribute-update fixtures (fake HTTP; no network requests):
  `tools/test_ranked_player_display.ps1`. Requires .NET 8 runtime and the Visual
  Studio C# compiler; the test runner needs no SDK or NuGet restore.

A full Blaze build and live two-client ranked team-select capture were not run
in this checkout: its .NET SDK and referenced Blaze/Zamboni projects are absent.
The updated Blaze server must be built/deployed with `MatchServerUrl` configured
before live clients can receive Elo labels. The client alone falls back to names.
