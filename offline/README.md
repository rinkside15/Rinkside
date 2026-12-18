# Offline features and local mods

| Folder | Where to start |
|---|---|
| [mods](mods/) | `mods.cpp` for mod loading, [shared filesystem](../shared/filesystem/) for file lookup |
| [franchise](franchise/) | `bagm32.cpp` for Be a GM, `fantasy_draft_check.cpp` for draft checks |
| [rosters](rosters/) | Roster upgrades, save migration and player type validation |
| [pwhl](pwhl/) | Women's hockey support and [save upgrades](pwhl/rinksave/) |

For overtime and penalty strength, see [shared gameplay](../shared/gameplay/overtime.cpp). For team art, see [shared frontend](../shared/frontend/). Check multiplayer compatibility when changing gameplay or roster data.
For GM Connected, see [online/client/gm-connected](../online/client/gm-connected/).
For data pack scripts, see [content tools](../tools/content/).

[Build the client](../CONTRIBUTING.md#build-only-what-you-changed) · [Shared systems](../shared/)
