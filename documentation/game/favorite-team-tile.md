# In-game favourite-team NHL schedule

The game now fetches current NHL schedules in the background and supplies ready results to the original main-menu TV tile. This is game code in `offline/`, `online/client/` and `shared/`, not launcher UI. Seattle/Vegas favourite choices and current Utah branding are now supported; see [modern favourite teams](modern-favorite-teams.md) for native bindings, assets and verification. The refresh limitation below remains.

## Play Now defaults

The favourite setter and the default team lookup both call `sub_82BAC198`.
For return addresses `0x82A7E5E8` and `0x82AB71A4`, the bridge uses the same
upcoming fixture as the tile and fills home at +16 and away at +20. It leaves
manual selections alone. Missing or expired fixtures and Seattle/Vegas virtual
IDs keep native defaults. No network request blocks team selection.

## Proven native path

The tile is `mcTeamMatchupContent` in `fe/ion/game/components/nhlbackgroundmovieplayer.big`, used by `fe/ion/game/background/nhlmainmenubackground.big`. It contains `mcDateText`, `mcDateReflection`, `imgHomeTeam` and `imgAwayTeam`. It is separate from `NHLMatchupPanel` and Blaze's ticker.

For the supported vanilla `default.xex`, registration `sub_833019C8` binds `ION_GameSetup.GetFavouriteTeamScheduleInfo` to callback `sub_832EFDD0`. The callback resets a result adapter and invokes provider vtable slot `+0x28`, verified live as `sub_82ACF1A8`.

The provider reads profile setting 28 through `sub_829F9E18`. This is a signed byte at the dynamic profile object's `1972 + setting` offset. The bridge observes that getter rather than hardcoding a heap address. Anaheim=0 and Toronto=27 were confirmed with separate menu selections. The legacy 30-slot abbreviation table (plus two host-only indices for Seattle/Vegas) is in `shared/frontend/favorite_schedule.h`; Winnipeg retains Atlanta's slot 1 and legacy Arizona slot 22 requests Utah (`UTA`). Only Anaheim/Toronto were visually verified end-to-end; the remaining mappings need broader team coverage.

The original provider calls `sub_82BAC198` for a 44-byte legacy schedule record. Offsets +8/+12 are zero-based month/day, +16/+20 home/away IDs; the unused tail contains allocator poison and is not interpreted. The provider explicitly constructs a 2015/2016 date. Baseline Anaheim was away at Minnesota and Toronto away at Montreal, both 24/10/2015.

The new bridge first runs the original provider, preserving its fallback. When a matching, future, representable host snapshot exists, it replaces `TYPE`, `HOME_TEAM_ID`, `AWAY_TEAM_ID` and `DATE` through the existing native setters `sub_826EB0E8` / `sub_826EB1D8`. Calls occur on the original guest thread in an isolated `rex::CallFrame`. The bounded ASCII date is placed in a reserved guest stack frame, never represented by a host pointer. `sub_826EAEE0` / `sub_8247F328` copy the NUL-terminated text into an owned, refcounted AptValueString before returning. Native byte-order helpers write the temporary bytes.

These addresses are specific to the supported XEX, not a portable contract for other game revisions.

## Host API and cache

`favorite_schedule.cpp` starts one worker during `OnPreSetup`, using the resolved game user-data directory. The profile getter only signals a selected team; the tile only reads a ready immutable snapshot. Network requests, JSON parsing, disk access and snapshot allocation stay on the worker. Separate per-team snapshots prevent one favourite's response from displacing another's.

The worker requests `https://api-web.nhle.com/v1/club-schedule-season/{TEAM}/now`. NHL currently returns an HTTP 307 to a season-specific URL; at most two redirects are followed, restricted to the exact HTTPS NHL API host. Normal TLS validation remains enabled. Request stages have 3-second timeouts, response reading has a deadline, and responses are bounded to 2 MiB. Requests are throttled to once per 15 minutes per selected club.

The season is discovered dynamically. If the returned season has no future scheduled game, the next season is calculated from its validated `currentSeason` field and requested. No fixed season is compiled in. Entries must have a valid UTC timestamp, `FUT`/`PRE` state, `OK` schedule state, and include the selected club. The earliest future entry wins regardless of response order or week. Unknown opponents are not silently skipped in favor of a later match.

Successful schedule JSON is atomically replaced at `<user_data_root>/nhl-schedule/{TEAM}.json`. Existing caches are loaded on the worker at startup, validated again, and used offline while they contain a future game. API failure retains a valid cache; otherwise the original provider remains the fallback. `NHL_SCHEDULE_OFFLINE=1` disables HTTP for reproducible offline tests without changing Windows networking.

The display is `DD/MM HH:MM`, using the Windows PC's local time zone, including its daylight-saving rules. On the tested Toronto-time-zone PC, 23:00Z was displayed as 19:00 and 17:00Z as 13:00. The native tile's away/home layout is retained; the tested away favourite appeared on the left.

## Known limitations / remaining work

* The provider runs on frontend refreshes/favourite changes, not continuously while the menu sits idle. A first uncached result that arrives after the script has read its fields requires another favourite refresh (switch away and back), or a subsequent launch with the warmed disk cache. Returning from an ordinary submenu does not reliably reconstruct the tile. No worker calls into the guest VM. A verified guest-thread APT invalidation bridge is still needed for automatic completion repaint.
* Seattle/Vegas now have isolated frontend identities and local logo assets; Utah uses current Mammoth branding. This adds favourite/tile support, not modern playable rosters. See [implementation and tests](modern-favorite-teams.md).
* Broader mapping coverage, preseason/playoff-specific presentation, and an explicit visible time-zone label remain follow-up work.

## Verification on 2026-10-24

The Windows Vulkan target builds successfully. The in-game menus remained responsive. The user navigated the controller menus; screenshots and native logs verified:

| Favourite | Home | Away | Visible date/time (PC local) |
| --- | --- | --- | --- |
| Toronto (27) | Edmonton (11) | Toronto (27) | 24/10 19:00 |
| Anaheim (0) | Philadelphia (21) | Anaheim (0) | 24/10 13:00 |

Switching Toronto to Anaheim updated the logos and date. Both text and reflected text fit the original tile. Live responses and separate offline-cache processes returned these same games. The offline fallback mechanism was tested independently of the game process; a full offline UI restart remains useful additional coverage.

Standalone tests compile the unchanged production schedule source with only logging stubbed:

```powershell
.\tools\tests\test_favorite_schedule.ps1 -Compiler 'C:\Program Files\LLVM\bin\clang++.exe' -Live
```

These cover invalid dates/times, finished/postponed entries, out-of-order games, wrong-club entries, unknown opponents, live requests for both clubs, and offline disk-cache reuse. They use a temporary cache, not the player's profile. No game-derived assets or captured memory are committed.

## Diagnostics and further testing

Build normally following `documentation/bootstrap.md`. For an isolated test (replace the game path):

```powershell
$gameRoot = 'C:\path\to\extracted\game'
$session = Join-Path $PWD 'out\favorite-tile-test'
New-Item -ItemType Directory -Force -Path $session | Out-Null
$env:NHL_FAVORITE_TILE_TRACE = '1'
& '.\out\build\win-amd64-vk-ffx\nhllegacy.exe' `
  --game_data_root "$gameRoot" --user_data_root "$session\user" `
  --cache_root "$session\cache" --log_file "$session\game.log" `
  --log_flush_interval 1
Select-String "$session\game.log" -Pattern 'favorite-tile|favorite-schedule'
```

`[favorite-schedule] ready` means the host result is available; `applied` means the native provider supplied it to the tile. The optional original-data probe is capped at 256 events. To test offline, restart the same test profile with `$env:NHL_SCHEDULE_OFFLINE = '1'`, then remove that environment variable afterward. To reproduce the read-only asset-symbol evidence:

```powershell
py .\tools\re\frontend_asset_probe.py "$gameRoot\_compiled" |
  Set-Content -LiteralPath "$session\frontend-symbols.json" -Encoding UTF8
```

Branch: `feature/ui`, based on launcher-revert commit `42eed2974367a1f8ffeee8bcaf99a3acda4c5c95`. Command-line fetch required unavailable authentication; the authenticated connector previously confirmed the remote branch at that baseline. Unrelated existing work, including launcher changes, was preserved and excluded from the feature commit.
