# Contributing to RinkSide

## Find the feature

| I want to change | Start here |
|---|---|
| Mod loading, roster upgrades, franchise or PWHL | [Offline features](offline/) |
| Lobbies, invites, chat, team play, spectating or netplay | [Multiplayer client](online/client/) |
| Sessions, accounts, relays, matchmaking or the website | [Services](online/README.md#services) |
| Overtime, profiles, startup, menus, input, media or frame pacing | [Shared client](shared/) |
| Desktop launcher, setup or game installer | [Launcher](launcher/) |
| Rosters, textures, music or other content packs | [Content tools](tools/content/) and [tool reference](documentation/tools/python-tools.md) |

The client is one executable. Put mode-specific changes with the feature that owns them.
Use `shared/` for systems that serve both modes. Keep renderer integration in `shared/renderer/`.
For example, put a chat overlay change in `online/client/ui/` and a general keyboard fix in `shared/input/`.

## Crash fixes

A fix lives with the feature it protects. The hooks below used to share one file.

| Symptom | Code |
|---|---|
| Front-end service lost in team select | [shared/frontend/service_guard.cpp](shared/frontend/service_guard.cpp) |
| Missing match component | [online/client/match/component_guards.cpp](online/client/match/component_guards.cpp) |
| Recursive career setup | [offline/franchise/career_init_guard.cpp](offline/franchise/career_init_guard.cpp) |
| GM Connected draft team selection | [online/client/gm-connected/team_source_guards.cpp](online/client/gm-connected/team_source_guards.cpp) |
| Invalid offline league list | [offline/franchise/list_guard.cpp](offline/franchise/list_guard.cpp) |
| Custom roster player type outside its table | [offline/rosters/player_type_guard.cpp](offline/rosters/player_type_guard.cpp) |

Keep reusable guard helpers in [shared/runtime](shared/runtime/). For the existing reproduction rig, see [null_guards_e2e.ps1](tools/e2e/null_guards_e2e.ps1).

## Build only what you changed

Run from the repository root. Each command builds independently and leaves the game closed.

```powershell
# Windows client, after completing the SDK and code generation steps
tools\build\_game_ffx_build.bat

# Launcher, setup and installer
cargo build --locked --workspace --manifest-path launcher/Cargo.toml

# Rust servers, protocol tools and harnesses
cargo build --locked --workspace --manifest-path online/rust/Cargo.toml

# C# Blaze server
dotnet build online/blazeserver/BlazeServer.csproj -c Release
```

Follow [client prerequisites](documentation/build-and-sdk.md) for the SDK and your own game files.
The [launcher guide](launcher/) lists platform dependencies. The C# build uses sibling checkouts
of BlazeSDK, ZamboniCommonComponents and ZProtocol. See [CI](.github/workflows/ci.yml) for their revisions.

## Before submitting

- Register new C++ translation units in [CMakeLists.txt](CMakeLists.txt). Use repository-relative paths for project includes.
- Check the [function index](documentation/re/function-index.md) and [hook guide](documentation/re/hooking-guide.md) before changing guest hooks. Edit generators in `tools/codegen/` for generated patches.
- Update the relevant [documentation](documentation/README.md). Describe which build and checks you ran. For gameplay changes, include reproduction steps and follow the [rig guide](documentation/workflows/testing-and-rigs.md).
- Keep game files, local databases, credentials, server keys and build outputs out of commits.

### Moving an existing checkout

The old `src/` tree is split across the three client folders above. Search by filename with
`git ls-files "*name.cpp"`. Server projects moved from `tools/` to `online/`.
The previous combined Rust workspace now has separate lockfiles and build outputs in
`launcher/` and `online/rust/`. Rebuild each workspace you use. Existing ignored local state
stays at its previous paths. Check your server configuration and back up local data before switching.
