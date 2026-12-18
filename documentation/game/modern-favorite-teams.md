# Seattle, Vegas and Utah favourite-team frontend support

The existing in-game favourite carousel now has Seattle Kraken and Vegas Golden
Knights as two additional entries at its end. The legacy Arizona entry displays
Utah Mammoth. All three have current names, colours, normal logos and reflected
picker logos, and work as opponents in the live next-game TV tile.

This is frontend identity/schedule support. It does not add Seattle/Vegas
playable rosters, player portraits, uniforms, arenas or franchise simulation
data. Existing game rosters remain the legacy rosters. Some decorative asset
families such as player-background portraits do not have modern equivalents.

## Native binding and ID separation

Live tracing established that `ION_Team.GetAttributes` reaches
`sub_82BDB1B0`; its integer `ASSET_ID` setter is called at LR `82BDB5CC`.
The result uses the existing `826EB0E8` / `826EB1D8` map setters, which copy
temporary guest strings into owned Apt values. Verified field keys include
`ASSET_ID`, `FULL_NAME`, `SHORT_NAME`, `ABBR_NAME`, `TEAM_COLOUR` and
`SECONDARY_COLOUR`. Native colour strings include the `0x` prefix.

Seattle/Vegas use frontend-only IDs `0x70000001` / `0x70000002` and art IDs
90001/90002. Utah retains native franchise slot 22 and uses art ID 90003.
The attribute provider translates a virtual ID to valid native team 0 before
running the original provider, then replaces only identity fields in its
result. Missing prepared art also translates virtual IDs safely before calling
the original provider. Guest register state is isolated with `rex::CallFrame`;
short ASCII strings are copied through a reserved guest stack buffer.

`sub_82BD0FE0` supplies team lists. The favourite picker was observed with
sort=0, filter=14 (`FILTER_FRANCHISE`), league=0 and argument7=0. A read-only
scan of all 579 game frontend BIGs found `FILTER_FRANCHISE` only in
`selectfavouriteteamscreen.big`. The hook captures the original 30 integer
entries through the actual array setter `sub_826EBA18`, then appends the two
virtual IDs. Other list filters and unexpected roster counts are unchanged.
The two choices are added only when both sets of art were prepared.

`ION_Profile.GetFavouriteTeamID` is shared with Play Now, practice, roster
editing and online team selection. Consequently a virtual value is returned
only for the picker's one immediate getter following its unique list request.
Subsequent getter calls retain the original native result. The picker restores
its saved extra-team selection across runs without exposing it as a playable
roster team.

The real favourite setter is `sub_82A7E588`. Its original body both stores the
profile byte and establishes Play Now defaults, so a Seattle/Vegas selection
is translated to native Anaheim (0) **before** that body runs. The host keeps
the actual extra selection separately. Ordinary native favourites clear the
extra preference through the verified script caller LR `826F19C8`; unrelated
native initialization does not clear it.

## Cache, persistence and assets

Schedule indices 30 and 31 represent SEA and VGK on the host. They are not
guest roster IDs. The schedule table now covers all 32 current clubs, including
legacy Arizona slot 22 -> UTA. Existing date validation, dynamic season lookup,
throttling and atomic JSON caches are retained. SEA/VGK are warmed once on the
worker at startup so their first picker selection can use a ready snapshot.

An extra preference (30/31, or -1 to use the native profile) is stored at
`<user_data_root>/nhl-schedule/favorite-choice.txt`. Updates and atomic disk
replacement occur on the existing schedule worker. The selected team's
snapshot is used when the native schedule provider runs; its native profile
read itself remains unchanged.

Official NHL SVG source and transparent PNG logos are in
`shared/assets/modern-teams`, with attribution and generation notes. PNGs are
embedded into the executable as Windows RCDATA. No runtime logo download or
new runtime package is required.

Before mounting the writable cache overlay, `PrepareAssets` reads the player's
own `_compiled/fe/ion/artassets/teamlogos/t0.big` and
`teamlogosreflection/r0.big`. It validates BIG/RefPack bounds and the supported
XPR2 ARGB8888 texture descriptors, preserves the original APT/geometry/header
data, and replaces only the tiled pixels. Normal textures are 256x256;
reflected textures are 256x512 with a mirrored fading lower half. BIGF's
payload length is little-endian; its directory offsets/lengths are big-endian.
The pixel addressing matches the SDK's `texture_util::GetTiledOffset2D`.

Six files are atomically written to the writable cache overlay:

* `fe/ion/artassets/teamlogos/t90001.big`, `t90002.big`, `t90003.big`
* `fe/ion/artassets/teamlogosreflection/r90001.big`, `r90002.big`, `r90003.big`

The game dump is not modified and generated game wrappers are not committed.
Art failure keeps the safe native fallback and logs the reason. A read-only
or differently modified/unsupported template therefore does not introduce
invalid native team IDs.

## Verification (2026-10-24, Toronto PC time zone)

The Windows Vulkan game build passed. Controller-driven tests verified all
three favourite choices and their new logos. The first run exposed the separate
reflection asset family; that was implemented and re-tested in the selector.
Screenshots confirmed Utah Mammoth's selected name/logo/reflection, Seattle and
Vegas neighbour logos, and the persisted Vegas selection after an offline
restart.

| Favourite | Matchup (away at home) | Displayed local time |
| --- | --- | --- |
| Seattle | Minnesota at Seattle | 24/10 22:00 |
| Vegas | Vegas at Columbus | 24/10 19:00 |
| Utah | Tampa Bay at Utah | 24/10 21:00 |

Native logs confirmed all three schedules applied. Seattle's tile and the
Vegas/Utah picker assets were visually checked. With Vegas saved, Play Now
opened normally at Anaheim/Minnesota team selection; no virtual roster team
was introduced. A complete new on-ice gameplay test was not required or run.

The final offline launch disabled HTTP via `NHL_SCHEDULE_OFFLINE=1`, loaded
Vegas's saved preference and cached next game, then reopened the picker with
Vegas selected. Live and offline-worker tests also passed for ANA, TOR, SEA,
VGK and UTA.

Reproduce tests after building the game (substitute your game path):

```powershell
.\tools\tests\test_favorite_schedule.ps1 -Compiler 'C:\Program Files\LLVM\bin\clang++.exe' -Live
.\tools\tests\test_modern_team_assets.ps1 -GameRoot 'C:\path\to\game' `
  -Compiler 'C:\Program Files\LLVM\bin\clang++.exe'
```

The asset test checks all six BIG wrappers, descriptor/geometry preservation,
reflection alpha, and all 589,824 tiled pixels against the embedded PNGs.
Malformed RefPack/BIG inputs are rejected. Tests use temporary output caches.
The seven existing frontend asset-parser tests also remain passing.

The earlier first-uncached-response repaint limitation is unchanged: a result
arriving after a native tile refresh is applied at the next normal refresh.
Broader decorative art families, localized new names, and modern playable
rosters are outside this change.
