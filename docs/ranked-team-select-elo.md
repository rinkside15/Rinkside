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
