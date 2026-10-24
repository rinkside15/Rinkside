# In-game favourite-team TV tile: investigation and diagnostics

Status: Phase 1. This change adds read-only, opt-in diagnostics. It does not replace the tile's data, contact the NHL API from the game, or add launcher UI. Do not treat the addresses below as a portable write-hook contract for another executable.

## Confirmed path (vanilla supported default.xex)

The actual tile is the `mcTeamMatchupContent` component in `fe/ion/game/components/nhlbackgroundmovieplayer.big`, used by `fe/ion/game/background/nhlmainmenubackground.big`. Its ION/APT constant pool names `ION_GameSetup.GetFavouriteTeamScheduleInfo`, `_ShowHomeVsAwayMatchup`, `HOME_TEAM_ID`, `AWAY_TEAM_ID`, `mcDate`, `mcDateText` and `mcDateReflection`. This is separate from `NHLMatchupPanel`, the generic matchup popup, and from Blaze's dynamic ticker.

Native registration `sub_833019C8` binds the method-name string at guest `0x82198CB0` to callback `sub_832EFDD0`. That callback resets a result adapter, then calls the schedule-provider interface's vtable slot `+0x28`. Read-only inspection of the running vanilla image resolved the provider to `sub_82ACF1A8`.

`sub_82ACF1A8` reads the profile's byte-valued setting 28 through vtable slot `+0x18`. The resolved getter `sub_829F9E18` returns the signed byte at `profile + 1972 + setting`. Observed favourite IDs: Anaheim 0, Toronto 27. The profile instance is dynamic; do not hardcode the observed heap pointer.

The provider calls `sub_82BAC198(team_id, output_record)` to find a legacy schedule entry. `sub_82BA9B78` copies a 44-byte record. The provider consumes record offsets `+8` as a zero-based month, `+12` as a zero-based day, `+16` as the home team and `+20` as the away team. Other fields remain unidentified. The database metadata contains `nhlschedule` and `nhlscheduledebug` tables, but the exact table/query used by this function has not yet been conclusively matched to those metadata names.

The provider **explicitly chooses 2015 or 2016** when constructing a date at `sub_82E27EC0`, then formats it with `sub_829FE3C0`. It writes named fields through its result adapter: integer setter `sub_826EB0E8` for `TYPE`, `HOME_TEAM_ID`, `AWAY_TEAM_ID`, and string setter `sub_826EB1D8` for `DATE`. Key-name handles are looked up dynamically by the original routine. The string setter builds a guest-owned string through `sub_826EAEE0` / `sub_8247F328`; it is not a fixed host-owned char array.

Baseline live observations on 2026-10-24: Anaheim versus Minnesota, 24/10/2015; after selecting Toronto, Toronto versus Montreal, 24/10/2015. A separate read of the profile getter's derived byte location changed from 0 to 27. No guest memory was modified during this investigation.

## Run the diagnostic build (PowerShell)

Build the normal Windows target, using the repository's BOOTSTRAP.md prerequisites and scripts. The new source is part of the game target. Do not rebuild the external launcher to test this feature.

From the repository root, substitute your own absolute game path:

```powershell
$gameRoot = "C:\path\to\extracted\game"
$session = Join-Path $PWD "out\favorite-tile-diagnostic"
New-Item -ItemType Directory -Force -Path $session | Out-Null
$env:NHL_VK_BACKEND = "1"
$env:NHL_FAVORITE_TILE_TRACE = "1"
$env:NHL_LOG_ASSET_OPENS = "1"
& ".\out\build\win-amd64-vk-ffx\nhllegacy.exe" `
  --game_data_root "$gameRoot" `
  --user_data_root "$session\user" `
  --cache_root "$session\cache" `
  --log_file "$session\game.log" `
  --log_flush_interval 1
```

This uses a separate diagnostic profile/cache. Reach the main menu, record the selected favourite team and visible tile, wait 20 seconds without navigating, then change favourite team through Customize -> Favorite Team and return. Test Anaheim and Toronto. Record the tile after entering/leaving a submenu as well, to establish the normal refresh triggers.

After exiting, collect the relevant lines:

```powershell
Select-String -Path "$session\game.log" -Pattern "\[favorite-tile\]"
Remove-Item Env:NHL_FAVORITE_TILE_TRACE -ErrorAction SilentlyContinue
Remove-Item Env:NHL_LOG_ASSET_OPENS -ErrorAction SilentlyContinue
```

Log lines include the favourite ID, provider entry/return-address context, legacy record words, and original named integer/date-string setter values. At most 256 diagnostic events are logged per process. All hooks call the original functions unchanged; no network work or file parsing is performed by these hooks. Diagnostic logging is off by default. Existing asset logging is separate and can generate a large log.

## Reproduce the asset-symbol evidence

No external Python dependencies are required:

```powershell
py .\tools\frontend_asset_probe.py "$gameRoot\_compiled" `
  --output "$session\frontend-symbols.json"
py -m unittest discover -s tools -p test_frontend_asset_probe.py
```

The probe reads BIGF entries, validates/decompresses the inspected 0x10FB RefPack variant, and writes a small symbol/offset report for the three candidate frontend assets. It never writes modified or decompressed game binaries. Tests use synthetic fixtures and contain no game assets.

## Gate before a live-data bridge

The script/native call chain is identified; a safe complete replacement is not yet verified. The remaining proof is:

1. Completed in the live diagnostic run below: native values for two favourite teams, month/day interpretation, and home/away orientation.
2. Establish whether the tile rereads its adapter while stationary or only during a scripted refresh. A worker completing an HTTP request must not invoke the guest VM from the worker thread or leave the tile stuck on the initial fallback.
3. Establish how to display modern opponents absent from the 30-team assets, particularly Seattle and Vegas, without supplying invalid team IDs or misleading logos. Legacy Arizona-to-Utah and the complete legacy team-ID mapping must be verified, not inferred from alphabetic order.
4. Verify a bounded date/time string fits both the visible and reflected text fields and respects their encoding/ownership. Reuse the guest string API; never store a host pointer in guest memory.

Only then add a host-side asynchronous schedule/cache service and apply results at the proven guest-thread refresh point. The NHL endpoint `https://api-web.nhle.com/v1/club-schedule-season/TOR/now` was successfully inspected: it supplies `currentSeason`, `clubTimezone`, game `startTimeUTC`, home/away abbreviations and game state. A future implementation should discover the season from that response, validate/filter/sort future games, handle a season with no remaining games, and persist successful results under the game user-data directory. Cached valid results precede the original legacy fallback. No season number should be compiled into the service.

## Repository baseline

Branch `feature/ui`, baseline `42eed2974367a1f8ffeee8bcaf99a3acda4c5c95` (launcher schedule revert). Command-line fetch requested authentication and failed; the authenticated GitHub connector confirmed the remote target branch still points to this exact baseline. Existing unrelated working-tree modifications were preserved.

## Compiled-hook verification (2026-10-24)

The Windows game was rebuilt successfully with the probes and launched using a separate test profile/cache. Its normal language/title screens and menus remained usable. Seven synthetic asset-parser tests pass, and the final parser succeeds on all three real candidate assets.

| Selection | Favourite ID | HOME_TEAM_ID | AWAY_TEAM_ID | DATE |
| --- | --- | --- | --- | --- |
| Toronto | 27 | 15 (Montreal) | 27 (Toronto) | 24/10/2015 |
| Anaheim | 0 | 14 (Minnesota) | 0 (Anaheim) | 24/10/2015 |

Both traces report `TYPE=0`. Toronto's legacy record prefix was `82046474,107,9,23,15,27`; Anaheim's was `82046474,105,9,23,14,0`. Month 9/day 23 produce October 24, confirming zero-based fields. The unused remainder of the 44-byte record contains allocator poison and must not be interpreted as additional initialized fields.

Toronto's provider ran twice at 09:41:06 local time. No further provider calls occurred during the subsequent idle-menu interval; unrelated favourite getter calls did occur. Changing the selection caused more provider calls, including intermediate favourite ID 1 and then Anaheim at 09:42:44. The trace did not hit its 256-event cap.

This proves the normal data-provider entry and values, but **not an asynchronous-completion repaint mechanism**. Do not call the guest VM from the network worker or treat the provider's address alone as proof of a safe refresh callback. The live NHL API/cache service is intentionally not implemented in this diagnostic checkpoint. The remaining diagnostic work is to trace the APT movie's content refresh/invalidation path and its text-field layout/ownership, and verify modern-opponent handling and the complete legacy-ID map before writing a bridge.
