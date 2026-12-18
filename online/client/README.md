# Multiplayer client source map

The C++ client builds into the game. [Server implementations](../README.md#services) build separately.
Existing callers can keep including [online.h](network/online.h). The feature headers below own the declarations.

## Find a fix

| Symptom or feature | Implementation |
|---|---|
| Online settings, identity, tunnel registration or ping | [online.cpp](network/online.cpp) |
| Guest import forwarding, Live requests or socket errors | [live_imports.cpp](network/live_imports.cpp) |
| DNS, peer addresses, console sign-in state or QoS | [xnet.cpp](network/xnet.cpp) |
| Port binding, packet delivery and tunnel routing | [datagrams.cpp](network/datagrams.cpp) and [direct path](network/direct_path.cpp) |
| Friend list, invites or session presence | [friends_invites.cpp](social/friends_invites.cpp) and [interface](social/friends_invites.h) |
| GM Connected league requests and ticket headers | [league_transport.cpp](gm-connected/league_transport.cpp) and [league fixes](gm-connected/) |
| Match settings and lobby sessions | [session settings](lobby/session_settings.cpp), [room interface](lobby/lobby_sessions.h), [match rules](match/match_rules.h) |
| Lobby form, session grid and pointer selection | [lobby_menu_assets.inc](lobby/lobby_menu_assets.inc) |
| Online 3v3, period length and tuner checks | [mode](match/three_on_three.cpp), [periods](match/period_length.cpp), [tuners](match/tuner_check.cpp) |
| Controller handoff on Team Play line changes with Club Rules off | [team_play_lines.cpp](match/team_play_lines.cpp) |
| Penalties and skater counts across modes | [shared overtime rules](../../shared/gameplay/overtime.cpp) |
| Roster mismatch or restoring a local roster | [roster_sync.cpp](match/roster_sync.cpp) and [guest roster API](../../shared/rosters/guest_roster.h) |
| Old save migration at boot | [rosters](../../offline/rosters/save_migration.cpp) and [PWHL](../../offline/pwhl/save_migration.cpp) |
| Country lookup during sign-in | [sign_in.cpp](profile/sign_in.cpp) |
| Player cards and ranked team names | [card assets](profile/player_card_assets.inc) and [name display](profile/ranked_names.inc) |
| HUT jerseys, logos and online lineup chemistry | [uniforms.cpp](hut/uniforms.cpp) and [online_lineup.cpp](hut/online_lineup.cpp) |
| HUT and EASHL Seasons menus | [seasons_menu.cpp](ui/seasons_menu.cpp) |
| Spectator screen assets | [state movies](spectating/spectate_state_assets.inc) and [UI](spectating/spectate_ui.cpp) |

## Build boundaries

- Add a new implementation file to [CMakeLists.txt](../../CMakeLists.txt). Keep feature-specific hooks beside the code they change.
- Asset `.inc` files use the private archive and image helpers in [branding_assets.cpp](../../shared/frontend/branding_assets.cpp). That file includes them in dependency order.
- [transport_internal.h](network/transport_internal.h) connects the socket and social implementations. [live_imports.h](network/live_imports.h) forwards calls to the SDK.
- [Build instructions](../../CONTRIBUTING.md) and [online behavior](../../documentation/online/client-online.md) explain how to compile and trace changes.
