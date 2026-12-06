# Launcher, installer, setup and release pipeline

This document covers everything that puts RinkSide on a player's PC and keeps it
current: the launcher, setup and installer (their own repository,
https://github.com/b9llach/rinkside-launcher, pinned by `release/launcher.ref`), the older C++ equivalents (`tools/launcher`, `tools/setup`, `tools/packager`),
the release packaging scripts (`release/`, `scripts/release.ps1`, `scripts/stage.ps1`)
and the publish scripts (`tools/deploy/publish_update.ps1`, `publish_rosters.ps1`).
The launcher is the player-facing program: it installs the game from the player's own
disc image, syncs rosters and pictures, signs in to the community server, starts the
game with the right environment, and updates itself. The game and servers are
documented elsewhere (see "Related docs").

The Rust programs are the shipped ones (`release/package_online.ps1 -Rust`, which
`scripts/release.ps1` always passes). The C++ launcher, setup and packager still build
in this repository but are not shipped.

## Where is ...

| Concept or task | File and symbol |
|---|---|
| Payload manifest (`payload/manifest.toml`) parser | `rinkside-launcher/crates/builder/src/manifest.rs`; writer is `release/package_online.ps1` |
| Windows release zip | `release/package_online.ps1` |
| Linux release tar.gz | `release/package_linux.ps1`, `release/linux_tar.py` |
| Publishing an update to the server | `tools/deploy/publish_update.ps1` |
| Publishing rosters and pictures | `tools/deploy/publish_rosters.ps1`, `tools/deploy/art_install.sh` |
| 32-team offline leagues in the roster pack | after `tools/roster_default.py` and `tools/gmc32_db.py`: `python tools/bagm32_roster.py --game <game> --puckpeak <repo>` (writes `_mods/db` and the marker `db/teams32.txt`; docs/bagm-32-teams.md). Ship it with the game release that has the matching code. |
| Whole release (build + package + publish) | `scripts/release.ps1`, `.github/workflows/release.yml` |
| Staging release | `scripts/stage.ps1` |
| Design-review / demo env vars for launcher and setup | `NHLLAUNCHER_DEMO`, `NHLLAUNCHER_TAB`, `NHLLAUNCHER_PREVIEW_MAC`, `RINKSIDE_SETUP_SCREEN` (see below) |
| The launcher, setup and installer code | https://github.com/b9llach/rinkside-launcher (`docs/launcher.md` there) |
| Which launcher commit a release ships | `release/launcher.ref`; fetched and built by `scripts/fetch_launcher.ps1` |

## How an install works on a player's PC (overview)

The activity list also shows offline mode menus and matches (for example `Menus: Be a GM` and `Playing Play Now`).
The game reports its detected mode and scoreboard state to `/api/activity` using the account passed by `game_env`,
including when started with Play offline. The existing player/status APIs supply the text to the launcher.
Both the updated game and match server are required; Discord is optional. Reports expire 45 s after the game stops
reporting, and online queue/lobby/match statuses take priority. Unknown offline modes with a scoreboard show
`Playing Offline Match`. See [game activity](game/frontend-and-assets.md#71-discord-rich-presence-srcdiscord_presencehcpp-nhldiscord_presence).


1. The player downloads one file, `RinkSide-Setup.exe` (Windows) or
   `rinkside-setup-linux`. Setup downloads the release archive
   (`/updates/download/RinkSide.zip` or `RinkSide-linux.tar.gz`) from the server,
   unpacks it into the chosen folder (default `%LOCALAPPDATA%\Programs\RinkSide` on
   Windows, `~/.local/share/RinkSide/app` on Linux), adds shortcuts and starts the
   launcher (`rinkside-launcher/crates/setup/src/install.rs`).
2. The release folder contains the launcher (`RinkSide.exe` / `rinkside`), the
   installer (`nhl-legacy-builder[.exe]`), `server.txt` (optional), `README.txt`,
   `THIRD-PARTY-NOTICES.txt` and a `payload/` folder (the prebuilt game port and
   runtime files, plus `manifest.toml`). No game assets ship.
3. On first launch the launcher shows the Install page. The player picks their own
   NHL Legacy `.iso` and an install folder; the launcher runs `nhl-legacy-builder
   install --iso <iso> --out <dir>` and follows its output. The installer verifies
   `default.xex` against the SHA-256 pinned in `payload/manifest.toml`, copies the game
   files off the disc into `<install>/game`, copies the payload files (`nhllegacy.exe`,
   DLLs, ffmpeg, ...) into `<install>`, and unpacks the `.big` archives into
   `<install>/game/_compiled` with the bundled QuickBMS-based extractor.
4. After the install the launcher fetches the server's roster pack and picture packs
   into `<install>/game/_mods` (the game reads `_mods` in place of `_compiled`, per
   `src/loose_tree_device.cpp` as cited in `packs.rs`).
5. Play online/offline: the launcher syncs packs, asks the server for a game ticket
   (online only), and starts `<install>/nhllegacy.exe` with environment variables and
   `--user_data_root <config dir>/saves/<account>`.
6. At every start (`auto_update` on, packaged release only) the launcher compares its
   own folder with the server manifest and swaps in changed files; payload game files
   are copied into the install folder.

## Files and folders on the player's PC

| Path | What |
|---|---|
| `%APPDATA%\NHLLegacyOnline\launcher.json` (Linux: `$XDG_CONFIG_HOME/NHLLegacyOnline`, usually `~/.config/NHLLegacyOnline`; dir mode 0700, file mode 0600) | Settings and session token. Same folder as the C++ launcher, so a switch keeps sign-in and saves. `RINKSIDE_CONFIG_DIR` replaces the folder (test builds). |
| `<config dir>/saves/<id_name or "local">/` | Per-account game save root (`--user_data_root`). |
| `<config dir>/logs/launcher.log` (`.log.1` past 512 KB) | The launcher's own log (`rinkside_core::launcher_log`): start, game start and exit code (named for loader failures such as `0xC0000142`, with the runtime DLL list), every notice shown, panics, the window failing to open. "Report a problem" sends its end. |
| `<config dir>/hashes.json` | SHA-256 cache for update checks (size + mtime keyed). |
| `<config dir>/setup.json` | Written by Setup: `{"install_dir": ...}`, so running Setup again offers to open the install. |
| `<launcher folder>/` | Launcher, `nhl-legacy-builder`, `payload/`, `server.txt`, `README.txt`, `THIRD-PARTY-NOTICES.txt`. Self-update replaces these. |
| `<launcher folder>/payload/manifest.toml` | Marks a packaged release and gives its version. |
| `<install>/nhllegacy.exe`, `rexruntime.dll`, `amd_fidelityfx_vk.dll`, `tunables_schema.tsv`, `msvcp140.dll`, `msvcp140_atomic_wait.dll`, `vcruntime140.dll`, `vcruntime140_1.dll` | Game port, kept in step with the payload by the updater. The four VC++ runtime DLLs are there only on a PC whose System32 runtime is missing or older than 14.44 (`updater::system_vc_runtime`). |
| `<install>/game/_compiled/` | Unpacked game archives (loose tree). |
| `<install>/game/_mods/` | Overlay the game serves first: `rosterpack.json`, `artpacks.json`, and the pack files. |
| `<install>/nhl_enhancements.ini` | The game's settings (graphics, voice); the launcher Settings page edits it. |
| `<install>/logs/*.log`, `logs/crash_*.txt` | Game logs and crash reports the launcher uploads. |
| `<install>/.nhl-legacy-install.incomplete` | Marker the installer creates at the start of a copy and removes on success. |
| `~/.local/share/RinkSide/prefix` (Linux only) | Proton/Wine prefix (`paths::prefix_dir`). |

## The launcher's code (its own repository)

The launcher, setup and installer (`rinkside`, `rinkside-setup`, `nhl-legacy-builder`, and the shared
`rinkside-core`) live in their own repository, https://github.com/b9llach/rinkside-launcher, split out
of `tools/rinkside-rs` on 2026-12-06. Its `docs/launcher.md` documents the crates file by file (settings,
paths, starting the game, Proton/Wine, self-update, packs, the HTTP client, the hardware ID, the
installer, the launcher and setup windows).

- A release builds it at the commit `release/launcher.ref` pins: `scripts/fetch_launcher.ps1 -Build`
  (Windows, into `out\launcher-src`) from `scripts/release.ps1`, and the Linux job of
  `.github/workflows/release.yml`. Bump the commit there to ship a launcher change.
- To build a release with a local launcher checkout, set `RINKSIDE_LAUNCHER_DIR` to it (a warning says
  when it is not at the pinned commit).

## Updates (launcher self-update)

Code: `rinkside-launcher/crates/core/src/updater.rs`. Publisher: `tools/deploy/publish_update.ps1`.

- Channel: Windows `/updates`, Linux `/updates/linux` (`updater::channel`). A 404 on the
  manifest means "no updates published".
- Manifest `<channel>/manifest.json`: `{version, published, files: [{path, sha256, size}],
  install: {"payload/nhllegacy.exe": "nhllegacy.exe", "payload/rexruntime.dll": ...,
  "payload/amd_fidelityfx_vk.dll": ..., "payload/tunables_schema.tsv": ...},
  vc_runtime: [{path: "payload/msvcp140.dll", sha256, size}, ...]}` (the VC++ runtime, only
  fetched by `ensure_vc_runtime`; publish_update.ps1 moves those four out of `files`).
- Files are fetched from `<channel>/<version>/<path>` (Caddy serves the `.gz` copies as
  gzip content encoding; see publisher).
- Procedure in `run_update(server, app_dir, install, cache_file, progress, token)`:
  1. For each manifest file: skip if the local file's SHA-256 (cached in `hashes.json`)
     matches. Else download to `<name>.new` (hash while streaming; retries; reuses a
     complete earlier `.new`), verify SHA-256, mark executable on Unix for extensionless,
     `.sh` and `.AppImage` files. The legacy-named launcher file is skipped unless the
     running launcher has that name.
  2. For each `install` entry: copy the payload file (the `.new` just downloaded, else the
     one in place) into the install folder when the hashes differ (via `.new`). Failure asks
     to close the game and stops before anything beside the launcher is swapped, so
     `payload/manifest.toml` (the version sent to `/api/game-ticket`) still names the release
     the install has; the server's 426 then starts the update again.
  3. Swap in, `payload/manifest.toml` last: a target equal to the running program is first
     renamed to `<name>.old` (renamed back if the swap fails) and `restart = true`; the new
     file is renamed over it (copy fallback; a `.new` that can't be removed after the copy is
     cleaned up next time).
  `progress` is in thousandths. Manifest paths go through `rinkside_core::join_rel` (see packs).
- Trust: only TLS to the configured server and the manifest's SHA-256 (from the same server).
  There is no signature, no downgrade check and `http://` servers are accepted; see
  "Update signing (not done)" below.
- The launcher passes its token so the staging server (which serves dev accounts only) can
  authorise. Production serves anyone.
- After a restart the new launcher runs `clean_old_files` (deletes `*.old`, and the legacy
  `NHL Legacy Online.exe` unless it is the running program).
- Only packaged releases (a `payload/manifest.toml` exists) update; version shown from that
  manifest, "dev" otherwise. macOS never updates.
- `auto_update` off keeps a local build. Settings "Check for updates" calls the same job.
- `finish_game_start` triggers an update on a 426 from `/api/game-ticket`.

### Update signing (not done)

Whoever controls the server's update folder or the DNS name of the default server can ship
a launcher that every player runs at the next start, and Setup runs the downloaded
`RinkSide.zip` with no check at all. Closing that needs a key pair the owner creates and
keeps offline; what the code would need:

- `publish_update.ps1` signs `manifest.json` (which holds every file's SHA-256 and the
  version) with the private key (Ed25519), as `manifest.json.sig` beside it, and the same for
  a small manifest of the Setup download.
- `rinkside-core` embeds the public key and verifies the signature in `run_update` before
  trusting any hash; Setup verifies the archive against its signed hash before unpacking.
  Verifying Ed25519 needs a crate (`ed25519-dalek` or similar; nothing in `Cargo.lock` does
  it today).
- Then, optionally: refuse a manifest whose version is older than the installed one (but
  leaving staging deliberately installs the older public release, so that needs an
  exception), and refuse `http://` servers for updates (the updater's unit tests and local
  test servers use plain HTTP).
- Key loss or rotation: the public key ships in the launcher, so a new key needs a release
  signed with the old one.

## Roster and picture packs

Code: `rinkside-launcher/crates/core/src/packs.rs`. Pack makers: `tools/roster_pack.py`,
`tools/art_pack.py` (see [tools/python-tools.md](tools/python-tools.md)). Publisher:
`tools/deploy/publish_rosters.ps1`.

- Format `.nhlpack`: bytes `NHLRPAK1`, u32 little-endian header length, JSON header
  `{name, files: [{path, source?, source_sha256, target_sha256, target_size}]}`, then per file
  a stream of ops: `0` copy (`u64 offset`, `u32 length`) from the player's own original file
  under `game/_compiled/<source or path>`, `1` literal (`u32 length`, bytes), `2` end of file.
  The original's SHA-256 must equal `source_sha256` and the result `target_sha256`, so a
  different game version fails and everyone gets identical files. `source` lets a new file
  (a new player photo) be derived from an existing one. Paths go through
  `rinkside_core::join_rel` (`lib.rs`, shared with the updater and the builder), which refuses
  a leading slash or backslash, any `.`/`..` component, `:`, control characters, a name ending
  in a dot or space, and Windows device names (`CON`, `NUL`, `COM1`, ... with any extension),
  on every system. A pack may make 1 GiB at most, and no file more than its `target_size`.
- Output is written under `<install>/game/_mods/<path>`.
- Roster pack: `sync_roster_pack(server, install)` GETs `/rosters/latest.json` (404 = none),
  compares its `sha256` with `_mods/rosterpack.json`, then downloads
  `/rosters/latest.nhlpack` and `apply_roster_pack`: nothing is written unless every file
  rebuilds and verifies; every new file is written as `<path>.new` first (a failure removes
  them and keeps the old pack); then the previous pack's files go, `rosterpack.json` lists the
  new files without `sha256`, the `.new` files are renamed into place, and `sha256` is added.
  An interrupted apply is therefore redone by the next sync and cleaned by
  `remove_roster_pack`, which undoes a pack. Picture chunks are written the same `.new` way.
- Picture packs: `sync_art_packs(server, install, options, done, total)` reads
  `/updates/art/index.json` `{chunks: [{name, file, sha256, size}]}`; options listed in
  `ART_OPTIONS` (only `jerseys2627`) add `/updates/art/option-<name>.json {chunks, replaces}`
  whose chunks replace the named chunks. Applied chunks are tracked in `_mods/artpacks.json`
  `{name: {sha256, files}}`. Only new or changed chunks download (to `/updates/art/<file>`,
  `file` must not contain `/` or `..`), stale chunks' files are deleted, state saved every 10
  chunks and on errors. `remove_art_packs` deletes them all.
- Server-side install of pictures: `tools/deploy/art_install.sh` deletes unlisted chunks,
  moves new chunks in, then swaps the index JSON last, so a launcher mid-sync never gets a 404.

## Release scripts and publishing

### `release/package_online.ps1` (used by `scripts/release.ps1`)
Params: `-Version`, `-OptBuild` (default `out\build\win-amd64-vk-opt`), `-DevBuild`,
`-SdkInstall`, mandatory `-BasePayload` (an earlier release's `payload\` supplying
`ffmpeg.exe`, `ffmpeg-LICENSE.txt`, `tunables_schema.tsv`, `extractor\*`, `manifest.toml`),
`-Server` (written to `server.txt`), `-OutDir` (`out\release`), `-Rust`, `-RustBuild`,
`-VcCrt` (the `Microsoft.VC143.CRT` folder; default: the newest under the vswhere-found VS).
With `-Rust` it takes `rinkside.exe` (renamed `RinkSide.exe`) and `nhl-legacy-builder.exe` from
`-RustBuild` (default `out\launcher-src\target\release`, where `scripts\fetch_launcher.ps1 -Build` builds them); without it, the C++ `RinkSide.exe`, `SDL3.dll`, packager and
DLLs. Payload: `nhllegacy.exe`, `rexruntime.dll`, `amd_fidelityfx_vk.dll`, base-payload files.
After zipping it adds the VC++ runtime the game imports (`msvcp140.dll`,
`msvcp140_atomic_wait.dll`, `vcruntime140.dll`, `vcruntime140_1.dll`) to the staged payload:
published as update files, not in the zip, and only fetched by PCs without a recent runtime
(see "VC++ runtime" above). The Rust launcher, setup and installer link the CRT statically.
Writes `payload/manifest.toml` (`[tool] version`, `sdk_version = "0.8.1"`, `port_build`,
`runtime_dll`; `[xex] title, sha256, size_bytes` copied from the base payload; `[port] exe,
exe_sha256`). Copies `README.online.txt` as `README.txt`, appends third-party notices, zips
`out\release\RinkSide-<Version>.zip` (contents: one `RinkSide-<Version>` folder), then adds a
copy of the launcher named `NHL Legacy Online.exe` into the staged folder (after zipping, so
the published update carries it for pre-rename launchers) and copies the setup to
`out\release\RinkSide-Setup.exe`.

### `release/package_linux.ps1`
Params `-Version`, `-Stage`, `-LinuxBin` (default `out\launcher-src\target\linux`), `-OutDir`.
Requires the Windows stage (with `payload\manifest.toml`) and the three Linux programs;
verifies `rinkside` and `rinkside-setup` are AppImages (ELF with `AI` magic). Copies the
Windows stage minus Windows-only files (`RinkSide.exe`, `NHL Legacy Online.exe`,
`nhl-legacy-builder.exe`, `SDL3.dll`, runtime DLLs at the top level), adds `rinkside` and
`nhl-legacy-builder`, `README.linux.txt` as `README.txt`, then runs `linux_tar.py` to create
`out\release\RinkSide-<Version>-linux.tar.gz` and copies `rinkside-setup-linux`.
`release/linux_tar.py <folder> <out.tar.gz> <exe names...>`: dirs 755, files 644, named
top-level programs 755, owner root, so it works without WSL.

### `release/package.ps1` (older, C++-era)
Builds/packages the whole port with the C++ packager into `out\release\nhl-legacy-recomp-<Version>.zip`
(`README.payload.md` as README, ffmpeg and extractor bundling from `nhl-database-studio`,
optional `-ShaderSeedDir`). Superseded for players by `package_online.ps1`.

### `release/fetch_ffmpeg.ps1`
Downloads the LGPL static `ffmpeg.exe` (VP6 movie bridge, `src/vp6_bridge.cpp`) into
`release/vendor/ffmpeg` (gitignored). Not part of the online packaging path directly:
`package_online.ps1` takes ffmpeg from `-BasePayload`.

### Other files in `release/`
`README.online.txt` (player README for the Windows zip), `README.linux.txt`, `README.payload.md`
(C++ packager README), `THIRD-PARTY-NOTICES.txt` (shipped licences).

### `tools/deploy/publish_update.ps1`
Params: `-Version`, `-Stage` (default `out\release\RinkSide-<Version>[-linux]`), `-Zip`,
`-Setup`, `-Ssh` (default `$env:NHL_PROD_SSH`; throws when neither is set), `-Key` (default
`$env:NHL_PROD_KEY`; `""` or neither uses the SSH config), `-Platform windows|linux`, `-Root` (default `/opt/nhl/updates`).
Steps: read the live manifest over SSH; for every staged file except `server.txt` compute SHA-256
and write the manifest; unchanged files (same SHA) are not uploaded and are hard-linked on the
server by `link_kept.sh`; changed files get a `.gz` copy; require the launcher at the top
(`RinkSide.exe` or `rinkside`); build `install` map (payload game files, see updates section);
tar and `scp` to the server; unpack into `<version>.new`, move any existing `<version>` folder aside (`<version>.old`) and the new one in, then replace
`manifest.json` atomically (that is the switch to the new release); delete all but the newest
other version folder (names starting with a digit). `-Zip` is installed as
`<root>/download/RinkSide.zip` or `RinkSide-linux.tar.gz`, `-Setup` as `RinkSide-Setup.exe` or
`rinkside-setup-linux`. Linux files go to `<root>/linux/`.

### `tools/deploy/publish_rosters.ps1`
Params `-Game <game folder>`, `-Name` (pack name shown in the launcher, default "Puck Peak 2026-27"),
`-Ssh` (default `$env:NHL_PROD_SSH`; throws when neither is set), `-Key` (default
`$env:NHL_PROD_KEY`), `-NoJerseys2627`. Runs `tools/roster_pack.py` to make `out\rosters\latest.nhlpack`,
`tools/art_pack.py` for picture chunks (option `jerseys2627` from `out\jerseys2627`, required
unless `-NoJerseys2627`; the code comment records that omitting it once dropped the option for every
launcher). Uploads new picture chunks and index files (chunk file names carry their SHA-256), runs
`art_install.sh` on the server, then installs `latest.nhlpack` as `/opt/nhl/match/latest.nhlpack`
(served by the match server as `/rosters/latest.nhlpack`). Pictures are published before rosters so
a roster that names new photos arrives after them.

### `scripts/release.ps1`
Params `-Version` (must match `x.y.z`), `-NoPublish`. Environment: `NHL_DEV_TREE` (checkout with
`generated\` and `third_party\`; junctions are created for missing ones), `NHL_BASE_PAYLOAD`,
`NHL_SERVER_URL` (required, no default), `NHL_PROD_SSH` (required unless `-NoPublish`). Steps: link inputs; build the optimized game with
`scripts\_build_vk_opt.bat` (configure once; requires `BUILD_EXIT=0` in its output); build the Rust
launcher at the pinned commit with `scripts\fetch_launcher.ps1 -Build` (into `out\launcher-src`); delete older `out\release` content; run
`package_online.ps1 -Rust`; unless `-NoPublish`, run `publish_update.ps1` with the zip and setup.
GitHub: `.github/workflows/release.yml` runs it on a self-hosted Windows runner (label
`nhl-release`) on a `v*` tag push or manual dispatch, then creates/updates the GitHub release with
`RinkSide-Setup.exe` and the zip; its `linux` job checks out the launcher repository at the
`release/launcher.ref` commit, builds the Linux programs on Ubuntu 22.04 (`build-linux.sh` there) and
attaches `rinkside-linux.tar.gz` (the whole `target/linux` folder: both AppImages and
`nhl-legacy-builder`). Publishing the Linux update is manual:
`package_linux.ps1 -LinuxBin <unpacked tar.gz>` then `publish_update.ps1 -Platform linux`.

### `scripts/stage.ps1`
`-Version`, `-Ssh` (default `vps`, an SSH alias), `-Key`. Sets `NHL_SERVER_URL` to
`NHL_STAGING_URL` or `https://rinksidestaging.customrl.dev`, runs `release.ps1 -NoPublish` and
`publish_update.ps1 -Root /srv/rinkside-staging/updates`; afterwards it restores the earlier
`NHL_SERVER_URL`. Only dev accounts signed in to staging get
the update (the launcher sends its token). See also `tools/deploy/staging/README.md` and
[workflows/deploy-and-operations.md](workflows/deploy-and-operations.md).

## Legacy C++ programs (still in the tree)

| Program | Source | Notes |
|---|---|---|
| C++ launcher `RinkSide.exe` (CMake target `nhllauncher`, `CMakeLists.txt`) | `tools/launcher/main.cpp` (about 1700 lines) + headers | Dear ImGui + SDL3 + WinHTTP, Windows only. Same `launcher.json` keys as the Rust one but fewer (`config.h`: server, token, username, install_dir, last_iso, offline, auto_rosters, auto_update). |
| Setup `RinkSide-Setup.exe` (target `rinksidesetup`) | `tools/setup/main.cpp` | Win32 window; downloads `/updates/download/RinkSide.zip` from the host in macro `RINKSIDE_SERVER` into `%LOCALAPPDATA%\Programs\RinkSide`, unpacks with Windows `tar.exe`, adds shortcuts, starts the launcher; if already installed just opens it. |
| Packager `nhl-legacy-builder.exe` | `tools/packager/` (`CMakeLists.txt`, `src/`) | Links `rex::runtime` for XDVDFS and SHA-256; Windows only (`wmain`). `manifest.toml.in` makes a dev payload manifest from `assets/default.xex`. Gated tests (`verify --iso` / `verify --from`) run only when the CMake cache variables `NHLLEGACY_TEST_ISO` / `NHLLEGACY_TEST_GAME_DIR` are set. |

C++ launcher headers: `config.h` (`Config`), `game_settings.h` (`GameSettings`, same ini),
`http.h` (WinHTTP `Request`), `updater.h` (`RunUpdate`, `HashCache`, same manifest protocol, no
Linux channel, no token), `rosterpack.h` (`ApplyRosterPack`, `SyncRosterPack`, `SyncArtPacks`),
`subprocess.h` (`Subprocess`, piped child used to run the builder). `main.cpp` has a feature the
Rust launcher does not show: `kStartProblems` / `CheckGameStart`: if the game exits within 60 s,
the launcher reads the newest game log and shows advice for known lines ("Failed to load vulkan-1",
"No Vulkan physical devices available", "Entrypoint XEX not found", "Failed to load XEX", ...).
(The Rust launcher has no equivalent; unknown whether another component does that.)

Packager source files (`tools/packager/src`): `main.cpp` (wide entry, interactive mode),
`cli.cpp/.h` (`ParseArgs`, `ProgressRenderer`), `installer.cpp/.h` (`RunInstall`, same three
stages and `[stage]` protocol), `input_check.cpp/.h` (`ResolveInput`, `DiagnoseImage`,
`ReadXexIdentity`: classifies what the player picked and gives plain messages: folder with one
disc image is redirected, archives (`PK`, `7z`, `Rar!`), Games-on-Demand (`CON `/`LIVE`/`PIRS`),
PS3/PS1/PS2/Wii/GameCube/original Xbox dumps, other image formats, wrong game (title id
`0x454109EC` is NHL Legacy) or wrong version), `errors.cpp/.h` (`ErrorCode` with those cases),
`iso_source.cpp`, `folder_source.cpp` (`GameSource` implementations, `game_source.h`),
`manifest.cpp/.h` (payload manifest parser). The Rust builder is a port of the core flow
(opening, hash check, copy, payload, unpack) without the `input_check` diagnosis.

## Gotchas

- Two implementations: the Rust and C++ launchers write to the same config folder; the Rust
  one is shipped. Edit the Rust one for behaviour changes; the C++ one is a fallback.
- The C++ launcher's `Config::Save` (`tools/launcher/config.h`) writes only its own 8 keys, so
  saving from it drops the Rust-only keys (`id_name`, `main_server`, `main_token`, `latest_art`,
  `classic_rosters`, `runner`, `proton_dir`, `theme`). The Rust launcher keeps unknown keys.
- The launcher's file name differs by platform (`RinkSide.exe` vs `rinkside`); the builder is
  expected next to it (`builder_name`). `NHL Legacy Online.exe` (legacy launcher name) is copied into the
  stage folder after the zip is made, so it is in the published update files but not in the install zip.
- `server.txt` is never published as an update file (each player's own setting) and only read
  on first run.
- A launcher inside the game folder cannot move the game (`start_move` refuses).
- Online play needs the newest release: the server answers 426 to `/api/game-ticket` otherwise.
- The launcher passes secrets (session token, game ticket) to the game only through environment
  variables.
- Paths in the manifest use forward slashes and are relative to the stage root; `publish_update`
  cuts them from the absolute stage path (a relative `-Stage` once produced wrong paths).
- In the launcher repo, keep `Cargo.toml`, `rinkside-launcher/crates/launcher/tauri.conf.json` and
  `rinkside-launcher/crates/setup/tauri.conf.json` versions (all `0.9.0`) in step (inferred: the release version
  shown in the launcher comes from `payload/manifest.toml`, not these).

## Related docs

- [architecture.md](architecture.md), [build-and-sdk.md](build-and-sdk.md)
- [online/client-online.md](online/client-online.md): what the game does with the `NHL_*` variables
- [servers/matchserver.md](servers/matchserver.md): the HTTP API and `/updates`, `/rosters` hosting
- [servers/zamboni.md](servers/zamboni.md): `rinkside-node`
- [tools/python-tools.md](tools/python-tools.md): `roster_pack.py`, `art_pack.py`
- [workflows/deploy-and-operations.md](workflows/deploy-and-operations.md)
- [game/frontend-and-assets.md](game/frontend-and-assets.md): `_compiled` / `_mods` loose tree
