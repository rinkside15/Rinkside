# Launcher, installer, setup and release pipeline

This document covers everything that puts RinkSide on a player's PC and keeps it
current: the Rust workspace `tools/rinkside-rs` (launcher, setup, installer, shared
core), the older C++ equivalents (`tools/launcher`, `tools/setup`, `tools/packager`),
the release packaging scripts (`release/`, `scripts/release.ps1`, `scripts/stage.ps1`)
and the publish scripts (`tools/deploy/publish_update.ps1`, `publish_rosters.ps1`).
The launcher is the player-facing program: it installs the game from the player's own
disc image, syncs rosters and pictures, signs in to the community server, starts the
game with the right environment, and updates itself. The game and servers are
documented elsewhere (see "Related docs").

The Rust programs are the shipped ones (`release/package_online.ps1 -Rust`, which
`scripts/release.ps1` always passes). The C++ launcher, setup and packager still build
but `tools/rinkside-rs/README.md` calls them "still build alongside for now".

## Where is ...

| Concept or task | File and symbol |
|---|---|
| Launcher settings file (`launcher.json`) load/save | `tools/rinkside-rs/crates/core/src/config.rs`: `Config::load`, `Config::save` |
| Where settings/saves live (config dir, prefix dir) | `crates/core/src/paths.rs`: `config_dir`, `data_dir`, `prefix_dir` |
| Per-account save folder passed to the game | `Config::save_dir` (`config.rs`), used by `launch::start_game` |
| Environment variables the game is started with | `crates/core/src/launch.rs`: `game_env`; online extras in `crates/launcher/src/app.rs`: `App::start_game` |
| Starting the game (Windows direct, Linux via Proton/Wine) | `launch::start_game`, `runner::Runner::command` |
| Proton / Wine discovery and choice (Linux) | `crates/core/src/runner.rs`: `detect_all`, `resolve`, `proton_rank` |
| AppImage environment cleanup for child programs | `launch::outside_appimage`, `appimage_cleanup` |
| Self-update (manifest, download, swap) | `crates/core/src/updater.rs`: `run_update`, `channel`, `clean_old_files` |
| Which release a launcher folder holds | `updater::release_version`, `updater::packaged_release` |
| Roster pack and picture pack apply/sync | `crates/core/src/packs.rs`: `read_pack`, `apply_roster_pack`, `sync_roster_pack`, `sync_art_packs`, `remove_roster_pack`, `remove_art_packs` |
| Roster pack binary format | `packs::read_pack` (magic `NHLRPAK1`), produced by `tools/roster_pack.py` / `tools/art_pack.py` |
| HTTP client used for the server | `crates/core/src/http.rs`: `request`, `get_to`, `retrying`, `download_to` |
| The game's own settings file (`nhl_enhancements.ini`) | `crates/core/src/game_settings.rs`: `GameSettings` |
| Microphone list for voice chat setting | `crates/core/src/audio_devices.rs`: `microphones` |
| Move the install to another folder | `crates/core/src/mover.rs`: `target_for`, `move_install` |
| Launcher behaviour (what every button does) | `crates/launcher/src/app.rs`: `App::call` (actions) and `App::tick` |
| View state sent to the window | `crates/launcher/src/view.rs`: `View` |
| Launcher entry point, first-run `server.txt`, legacy rename | `crates/launcher/src/main.rs`: `main` |
| Running the installer and parsing its output | `crates/launcher/src/installer.rs`: `start`, `InstallState::take_line` |
| Background job helper | `crates/launcher/src/jobs.rs`: `Job<T>` |
| Profile page data mapping, ranks | `crates/launcher/src/profile.rs`: `profile`, `recent_games`, `rank_index` |
| Launcher window (HTML/CSS/JS) | `crates/launcher/ui/index.html`, `app.js`, `styles.css`, `theme-boot.js` |
| Installer (disc image -> install) | `crates/builder/src/install.rs`: `run`; `main.rs` (CLI) |
| XDVDFS (.iso) reader | `crates/builder/src/xdvdfs.rs`: `DiscImage` |
| Setup (the one file players download) | `crates/setup/src/main.rs`, `crates/setup/src/install.rs`: `install`, `download_url` |
| Payload manifest (`payload/manifest.toml`) parser | `crates/builder/src/manifest.rs`; writer is `release/package_online.ps1` |
| Windows release zip | `release/package_online.ps1` |
| Linux release tar.gz | `release/package_linux.ps1`, `release/linux_tar.py` |
| Publishing an update to the server | `tools/deploy/publish_update.ps1` |
| Publishing rosters and pictures | `tools/deploy/publish_rosters.ps1`, `tools/deploy/art_install.sh` |
| 32-team offline leagues in the roster pack | after `tools/roster_default.py` and `tools/gmc32_db.py`: `python tools/bagm32_roster.py --game <game> --puckpeak <repo>` (writes `_mods/db` and the marker `db/teams32.txt`; docs/bagm-32-teams.md). Ship it with the game release that has the matching code. |
| Whole release (build + package + publish) | `scripts/release.ps1`, `.github/workflows/release.yml` |
| Staging release | `scripts/stage.ps1` |
| Building the Rust programs | `tools/rinkside-rs/build.ps1`, `build-linux.sh`, `wsl-setup.sh` |
| Design-review / demo env vars for launcher and setup | `NHLLAUNCHER_DEMO`, `NHLLAUNCHER_TAB`, `NHLLAUNCHER_PREVIEW_MAC`, `RINKSIDE_SETUP_SCREEN` (see below) |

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
   launcher (`crates/setup/src/install.rs`).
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

## Cargo workspace: `tools/rinkside-rs`

`Cargo.toml` workspace members: `crates/core` (`rinkside-core`), `crates/builder`
(`nhl-legacy-builder`), `crates/launcher` (`rinkside`), `crates/setup`
(`rinkside-setup`), `crates/node` (`rinkside-node`). Version `0.9.0` (workspace),
Rust 1.92+, release profile `opt-level 3`, thin LTO, `codegen-units 1`, `strip`. Tauri 2.12, ureq 2
(gzip, json), sha2, dirs, open. `README.md` in the folder is the short human version.

`rinkside-node` is the game host agent that supervises match servers for Blaze. It has
no window and is documented in [servers/zamboni.md](servers/zamboni.md) (design notes
in `docs/orchestrator-design.md`); it is not part of the player release.

### Building: `build.ps1`, `build-linux.sh`, `wsl-setup.sh`

- `build.ps1 [-Linux [-Distro rinkside-jammy]]`: `cargo build --release --workspace`,
  then `cargo test --release --workspace -q`; Windows outputs in
  `tools/rinkside-rs/target/release` (`rinkside.exe`, `rinkside-setup.exe`,
  `nhl-legacy-builder.exe`). With `-Linux` it rsyncs the folder into the WSL distro
  (default `rinkside-jammy`, Ubuntu 22.04) and runs `build-linux.sh`, copying results
  to `target/linux`.
- Both scripts set `CARGO_ENCODED_RUSTFLAGS=--remap-path-prefix=<Cargo home>=cargo`, so the
  programs carry `cargo/registry/...` in dependencies' panic locations instead of the build
  account's home folder. It replaces any `RUSTFLAGS` set in the environment.
- `build-linux.sh`: builds `nhl-legacy-builder`, runs the tests, then
  `cargo tauri build --bundles appimage` in `crates/launcher` and `crates/setup`.
  Outputs in `target/linux`: `rinkside` (launcher AppImage), `rinkside-setup`
  (setup AppImage), `nhl-legacy-builder`. AppImages carry WebKitGTK, GTK, libsoup;
  they need glibc 2.35+ from the system. Sets `APPIMAGE_EXTRACT_AND_RUN=1` and strips
  `/mnt/` entries from `PATH`.
- `wsl-setup.sh`: one-time root script installing build dependencies, Rust and
  `tauri-cli` in the WSL distro.
- CI: `.github/workflows/ci-linux.yml` (runs on changes under `tools/rinkside-rs/**`)
  and the `linux` job in `.github/workflows/release.yml` run `build-linux.sh` on
  Ubuntu 22.04.
- The launcher and setup draw with the system WebView2 on Windows. A plain `cargo
  build` on Linux needs `webkit2gtk-4.1` and `libsoup-3.0` dev packages.
- `.gitignore` ignores `target/`; each Tauri crate ignores its generated `gen/`.

### Crate `rinkside-core` (`crates/core`)

Shared logic for launcher, setup and installer. `lib.rs` exports:
`GAME_RUNS_HERE` (false on macOS: the launcher runs there for sign-in/profile/friends
but installs, game start and updates are off), `sha256_hex`, `hex`, `sha256_file`.

#### `config.rs`
- `DEFAULT_SERVER`: the community server URL the launcher and game connect to (the
  game also reaches the Blaze server and the tunnel at its host). `WEBSITE`: the
  public site that forwards to it. `shown_server`, `shown_host` display the website
  address for the default server; the launcher still connects to `DEFAULT_SERVER`
  itself because large downloads time out through the forwarder and Blaze/tunnel
  ports are not forwarded.
- `struct Config` fields (JSON keys in `launcher.json` match the field names):
  - `server`: server URL. `main_server`, `main_token`: while on staging, the main
    server and its session to return to ("" otherwise).
  - `token`: session ("" = signed out). `username`; `id_name`: the sign-up name the
    game's XUID, saves and clubs are built from; it stays when the username changes
    ("" = username).
  - `install_dir`: folder holding `nhllegacy.exe`. `last_iso`.
  - `offline`: "Play offline (no account)". `latest_art` (default true): keep the
    server's player photos, logos and 2026-27 jerseys installed; looks only.
    `classic_rosters` (default false): the game's own 2014-15 rosters, offline only.
    `auto_update` (default true): install the server's release on start.
  - `runner` ("auto" or a path to a Proton `proton` script / `wine`), `proton_dir`
    (extra folder of Protons), `theme` ("light"|"dark"|"system").
  - Unknown keys are kept in `extra` and written back unchanged.
- Legacy keys handled on load: a file without `latest_art` gets `true`;
  `jerseys_2627`, `latest_packs`, `auto_rosters` are dropped. A leading UTF-8 BOM is
  stripped. Invalid `theme` becomes "light"; empty `runner` becomes "auto".
- `save` writes pretty JSON via `write_private` (0600 on Unix) to `launcher.json.tmp`, then
  renames it over `launcher.json`, so an interrupted save keeps the old settings.
- `switch_to_staging(url, token)` / `switch_to_main()`: swap `server`/`token` with
  `main_server`/`main_token` (returns false when already on staging / not on staging).
  Unit-tested.
- Helpers: `wants_art` (`latest_art && !classic_rosters`), `art_options`
  (`["jerseys2627"]` or empty), `id_name`, `save_dir`, `game_path`, `installed`,
  `server_host`, `host_of`.

#### `paths.rs`
`config_dir` (creates it; `RINKSIDE_CONFIG_DIR` override), `data_dir`, `prefix_dir`,
`self_path` (the AppImage file when `APPIMAGE` is set, else the current exe),
`exe_dir`, `GAME_EXE = "nhllegacy.exe"`, `builder_name`, `launcher_name`,
`guest_path` (a Linux path as Wine sees it: `Z:` plus backslashes; unchanged on
Windows).

#### `launch.rs`
- `game_env(cfg)`: always sets `NHL_PROFILE_NAME` (username or "Player"),
  `NHL_MATCH_SERVER` (server URL), `DISABLE_CH_LAYER=1` (turns off a trainer's Vulkan
  layer; the code comment records GPU-reset crashes caused by it). Sets
  `NHL_PROFILE_ID` (`id_name`) when a username exists and `NHL_ACCOUNT_TOKEN` when a
  token exists. These are read by the game (`src/name_tags.h`, `src/account.h` as
  cited in the code).
- `start_game(cfg, env)`: errors on macOS or when no runner is found; builds the
  command from `runner::resolve(...).command(exe)`, adds `--user_data_root
  <guest_path(save_dir)>`, the env, `current_dir = install_dir`, null stdin, spawns.
- `outside_appimage(cmd)`: when running from an AppImage, removes AppImage-specific
  variables (`APPIMAGE_VARS`, `APPIMAGE_SET_VARS`) and strips AppImage folders from
  search-path variables (`APPIMAGE_PATH_VARS`) for the child. Without this Proton's
  Python looked inside the AppImage ("No module named 'encodings'").
- `hide_console` (Windows `CREATE_NO_WINDOW`), `start_detached`, `running`.

#### `runner.rs`
`enum Runner { Native, Proton{name, proton, steam_root}, Wine{wine} }`.
`label`, `setting` (value stored in `Config.runner`), `command(exe)` (Proton:
`proton run <exe>` with `STEAM_COMPAT_DATA_PATH=<prefix>` and
`STEAM_COMPAT_CLIENT_INSTALL_PATH`; Wine: `WINEPREFIX=<prefix>/pfx`,
`WINEDLLOVERRIDES=mscoree,mshtml=`). `detect_all(proton_dir)`: Windows returns
`[Native]`; Linux returns Protons (Steam roots `.steam/root`, `.steam/steam`,
`.local/share/Steam`, Debian and Flatpak installs; every library in
`libraryfolders.vdf`; `compatibilitytools.d`; `/usr/share/steam/compatibilitytools.d`;
`STEAM_EXTRA_COMPAT_TOOLS_PATHS`; the `proton_dir` setting) sorted newest first by
`proton_rank` (numbered releases, then Experimental, then other names), then `wine` on
`PATH`. `resolve(setting, proton_dir)`: "auto"/empty picks the best; a path picks that
Proton (folder or script) or wine program.

#### `updater.rs` (self-update)
See "Updates" below. Exports `channel`, `UpdateResult{version, changed, restart}`,
`LEGACY_LAUNCHER = "NHL Legacy Online.exe"`, `run_update`, `clean_old_files`,
`release_version`, `packaged_release`.

#### `packs.rs` (roster and picture packs)
See "Roster and picture packs" below.

#### `http.rs`
Blocking ureq client, one shared agent (connect timeout 5 s, read/write 60 s, user
agent `RinkSide/1`). `HttpResult{status, body, raw, error, token}` (status 0 = unreachable).
`request(method, base, path, Body, token)` adds `Authorization: Bearer <token>` (and, for the sign-in and game-ticket
paths in `hwid::wants_hwid`, the machine's hardware ID as `X-RinkSide-Hwid`, `crates/core/src/hwid.rs`, see
[online/moderation.md](online/moderation.md)) and records
the token in the result (the launcher signs out on a 401 only if it is still the current one).
`get`, `get_to` (streams to a writer; error bodies not written), `retrying` (up to 3
tries, waits 1 s then 3 s, retries status 0 and 5xx only), `download_to(url, out,
progress, cancel)` (used by Setup; checks `Content-Length`), `url_path`
(percent-encoding). Call from worker threads only.

#### `game_settings.rs`
`GameSettings::load(install_dir)` reads `<install>/nhl_enhancements.ini` (`key=value`
lines), typed getters `int`/`bool`/`str`, setters, `save` rewrites the whole file and
keeps unknown keys. The in-game F1 menu writes the same file (format owner:
`renderer/core/nhl_settings.h`).

#### `audio_devices.rs`
`microphones()`: Windows lists capture endpoints via PowerShell `Get-PnpDevice`
(instance ids `SWD\MMDEVAPI\{0.0.1.*}`); Linux parses `pactl list sources`
descriptions, skipping "Monitor of" entries. Names feed the game's
`voice_input_device` key.

#### `mover.rs`
`target_for(from, chosen)` (the chosen folder if empty/new, else a subfolder named
like the current one), `move_install(from, to, done, total)`: refuses a target inside
the game folder (checked on the nearest existing ancestor, so a target several new levels
deep is caught too) or a non-empty target; tries `rename`; on failure copies every file
(counting bytes), deletes the old folder, and on copy failure removes the partial
copy. Returns the new folder plus a note if the old one could not be deleted.

### Crate `nhl-legacy-builder` (`crates/builder`)

The installer, no window. Same commands and output as the C++ packager (so either
launcher can run either one).

- `main.rs`: CLI `install --iso|--from <path> --out <dir>`, `verify --iso|--from`,
  options `--payload <dir>` (default `<exe dir>/payload`), `--runner <path>` (Linux:
  Proton/wine for the unpacker; default from `launcher.json`), `--help`, `--version`.
  With no arguments it prompts for the dump and install folder (default `NHL Legacy`)
  and waits for Enter. `--iso` and `--from` are mutually exclusive; one is required.
  Exit codes: 0 ok, 1 install error (`ERROR: <text>` on stderr), 2 usage.
- `install.rs`: `run(opts)`: load manifest; open source; hash `default.xex`; compare
  size and SHA-256 with the manifest (`HashMismatch`); `verify` stops here. Install:
  create `<out>/game`, write-probe `<out>/.write_probe`, check free space (`needed =
  bytes on disc + payload size + 256 MB slack`), write the `.nhl-legacy-install.incomplete`
  marker, then three stages:
  1. `[stage] 1/3 Copying the game from your disc`: `Source::extract_all` into `<out>/game`.
  2. `[stage] 2/3 Installing RinkSide`: copy every top-level payload file except
     `manifest.toml`, `*.md`, `README*` into `<out>`; fails if the `[port] exe` is
     missing.
  3. `[stage] 3/3 Unpacking the game's archives (a few minutes)`: optional.
     `find_unpacker` looks in `payload/extractor` for `fightnight.bms` plus
     `extract_big_cli` and `quickbms` (native builds if present, else the `.exe`
     builds run through the resolved runner). Runs `extract_big_cli --quickbms ... --script
     fightnight.bms --source <game> --target <game>/_compiled`. Progress weights archives by
     size and estimates the running one from the growth of the unpacked tree
     (`TreeSize`). Failure (no unpacker in the payload or nothing to run it, a spawn error,
     a non-zero exit) fails the install with `ExtractFailed`: the game would run from the
     `.big` files, but roster and picture packs are built from `game/_compiled`.
  The marker is removed on success (it stays after any failure).
- `source.rs`: `Source::{Iso(DiscImage), Folder{..}}`; `open`, `describe`,
  `hash_default_xex`, `list`, `extract_all` (4 MB chunks read from the file, not the
  mapping, so a read error is an error, not a crash; maps write failure to `DiskFull` or
  `ExtractFailed`). Every destination is built with `rinkside_core::join_rel` and checked
  before anything is written. Folder input needs `default.xex` at its root.
- `xdvdfs.rs`: `DiscImage` reads Xbox 360 XDVDFS/GDFX via memory mapping; entry names
  `join_rel` refuses (`..`, `C:x`, device names, trailing dot or space) make the image
  `Truncated`, as does a directory table listed twice; looks for the
  `MICROSOFT*XBOX*MEDIA` descriptor in sector 32 at partition offsets `0x0`, `0xFB20`,
  `0x20600`, `0x2080000`, `0xFD90000`, `0x18300000`; walks the directory trees with an
  explicit stack (depth cap 256, cycle detection). Mirrors the SDK's
  `DiscImageDevice`.
- `manifest.rs`: reads `payload/manifest.toml` (simple `key = value`): `[tool] version`,
  `[xex] title`, `sha256`, `size_bytes`, `[port] exe`. Requires `xex.sha256` (64 chars)
  and `port.exe`.
- `errors.rs`: `Code` enum (InputMissing, NotXdvdfs, Truncated, NoDefaultXex,
  HashMismatch, BadPayload, DiskFull, OutDirUnwritable, ExtractFailed) with player-facing text.
  The Rust builder has fewer codes than the C++ one (see below): the "what did you pick"
  diagnosis (`input_check.cpp`) is C++ only.
- `progress.rs`: output protocol the launcher parses. `[stage] n/3 text` lines start a
  step; `  12.3%  45.6 MB/s  <file>` redrawn with `\r` (throttled to 100 ms) is the step's
  progress.

### Crate `rinkside` launcher (`crates/launcher`)

Tauri 2 app. Window config `tauri.conf.json`: label `main`, 1200x740 (min 960x620),
frameless (`decorations: false`), starts hidden and shows itself after first draw (a
2.5 s fallback in `app::start`). CSP allows only `'self'` and Discord's CDN images.
`tauri.linux.conf.json`: transparent window, AppImage bundle, category Game.
`capabilities/default.json` limits window permissions to minimize, maximize,
close, show, focus, drag/resize. Windows 11 rounded corners via `DwmSetWindowAttribute`
in `main.rs`.

Architecture: Rust owns all state; the window only draws. `ui/app.js` calls the
Tauri command `call(action, args)` (returns the new `View`) and listens to the `state`
event; `snapshot` returns the first `View`. A thread in `app::start` calls `App::tick`
every 100 ms and emits `state` when the `View` changed (`PartialEq`). The tick re-reads
`rosterpack.json` only while a roster sync runs or after one, and rebuilds the friends and
online lists only when an answer or the username changed.

#### `src/main.rs`
`main`: handles `--apply-roster-pack <pack> <install folder>` (headless; exit 0/1).
If the launcher file is the legacy `NHL Legacy Online.exe` and `RinkSide.exe` exists,
starts it and exits (rename handover). Then one launcher per settings folder: it takes an
exclusive lock on `<config dir>/launcher.lock`, waits up to 10 s for it (a launcher its own
self-update started) and otherwise exits silently. On first run (no `launcher.json`) reads the
first line of `server.txt` beside the launcher as `cfg.server` (release builds written
by `package_online.ps1 -Server`; `publish_update.ps1` never uploads it). Starts a thread
that calls `clean_old_files` 10 times at 1 s intervals. Then `start_update` (if
`auto_update`), `start_art_sync`, `sync_rosters_now`, and the Tauri builder.

#### `src/app.rs` (`App`)
`App::new` picks the start page (`Play` when installed or game unsupported, else
`Install`), `NHLLAUNCHER_TAB=<page>` overrides it. Window pages in `ui/index.html`:
Play, Lobbies, Profile, Install, Account, Settings. Each long-running task is a
`Job<T>` (`jobs.rs`: one thread per slot, result taken once by the next tick).

Actions handled in `App::call` (names sent by `app.js`):
`navigate`, `set_friends_open`, `set_theme`, `log_in`, `create_account`
(`POST /api/login`, `/api/register`), `choose_iso`, `choose_install_folder`,
`browse_runner`, `browse_proton_dir`, `proton_dir_edited`, `iso_edited`,
`install_to_edited`, `install`, `move_install`, `use_folder` (adopt an existing
install folder containing `nhllegacy.exe`), `get_rosters`, `set_classic_rosters`,
`gmc_roster_use` / `gmc_roster_browse` / `gmc_roster_remove` / `gmc_roster_refresh` (GM Connected custom
roster, `gmc_roster.rs`: the game's roster saves found under the save folder's
`<profile>/454109EC/Headers/00000001/*.header` named `ROSTER1...`, sent to `/api/gmc/roster`; the Rosters
card's "GM Connected league roster" picker, shown when signed in on the 2026-27 rosters),
`gmc_league_delete` (`gmc_leagues.rs`: the card's "Your GM Connected leagues" list from `/api/gmc/leagues`,
asked once per sign-in and on opening Install; Delete asks for a second click, then `DELETE /api/gmc/leagues/<id>`),
`set_latest_art`, `play_online`, `play_offline`, `report_problem`, `refresh_profile`,
`open_leaderboard`, `accept_friend`, `remove_friend`, `add_friend`, `refresh_friends`,
`set_graphic`, `set_voice_input`, `set_voice_enabled`, `set_runner`, `check_updates`,
`set_auto_update`, `discord_login`, `discord_link`, `discord_reset`, `discord_cancel`,
`discord_unlink`, `sign_out`, `set_staging`, `change_username`, `change_password`.
Unknown actions are logged.

Server endpoints the launcher calls (base is `cfg.server`; Bearer token when signed in):
`POST /api/login`, `/api/register`, `/api/logout`, `/api/password`,
`/api/account/username`, `/api/discord/start`, `/api/discord/poll`, `/api/discord/unlink`,
`GET /api/me`, `/api/staging`, `/api/players/<name>`, `/api/friends`, `POST /api/friends`,
`DELETE /api/friends/<name>`, `GET /api/online`, `/api/lobbies`,
`POST /api/game-ticket`, `/api/reports`, `/api/auth/main` (on the staging server), plus
`/updates/...` and `/rosters/latest.*` below. Server side: [servers/matchserver.md](servers/matchserver.md).

Behaviours by feature:
- Install: `start_install` runs `installer::start` (builder next to the launcher,
  `install --iso --out`, plus `--runner` on Linux). `finish_install` accepts success only
  when exit code is 0 and `<dir>/nhllegacy.exe` exists; then stores `install_dir`/`last_iso`,
  goes to Play, and syncs rosters and pictures. Failure text is the builder's `ERROR:` line.
  Overall install bar weights stages 35% / 5% / 60% (`STAGE_SHARE` in `installer.rs`).
- Updates, installs, moves and game starts exclude each other: `start_update` refuses while
  an install, a move or a game start runs; `start_install` (with a toast), `start_move` and
  Play refuse while an update runs (`busy_with_game_files` includes the update, and the Play
  buttons show busy via `launch_busy`). So a self-update restart never cuts one off.
  `use_folder` starts an update (when `auto_update`) to bring that install's game program
  in line. "Update now" (`get_rosters`) refuses during a game start or a move.
- Play (`start_game(online)`): refuses while launch/art/roster/move/update jobs or the game run;
  `classic_rosters` starts the game offline directly without syncs. Online without a
  token navigates to Account. Online env adds `NHL_ONLINE=1`, `NHL_ONLINE_SERVER=<host>`,
  `NHL_ONLINE_TUNNEL=<host>:47801`, `NHL_RINKSIDE_VERSION`, `NHL_RINKSIDE_PLATFORM`
  (`windows`/`linux`). Prep thread: `sync_art_packs`, `sync_roster_pack`, then (with a
  token) `POST /api/game-ticket {version, platform}`. HTTP 401 = signed out; 426 = a newer
  release exists: shows the server's message and starts an update instead of the game; 403 =
  the account or computer is banned (or the server needs `--require-hwid`): `LaunchPrep.refused`,
  shown for 30 s (`notice`, also used for a 403 sign-in) and the game is not started. The
  ticket goes to the game as `NHL_ONLINE_TICKET`. A failed sync does not block starting.
- Crash reports: `upload_crash_reports` sends the oldest unsent `<install>/logs/crash_*.txt`
  (plus up to 2 MB of the session log created before the crash) to `POST /api/reports`
  as `text/plain`, then renames the file to `.sent`. `report_problem` sends, installed or
  not (signed in only): a header (`log none` when there is no game log), the launcher
  version and Windows build, the runtime DLL list (`launcher_log::runtime_dlls`: every copy
  of the VC++ runtime, `vulkan-1.dll` and common mod DLLs the loader could pick, game
  folder, System32, then PATH, with file versions, plus the game folder's DLLs), the last
  256 KB of `launcher.log`, then the newest game `.log` (up to 3 MB). Only the end of a log
  is read (`read_tail`).
- VC++ runtime: every Play first runs `updater::ensure_vc_runtime` in the prep job (the
  classic-rosters start too). When System32 has all four DLLs at `VC_RUNTIME_MIN` (14.44,
  the game's MSVC toolset) or newer, or the game folder already has them, nothing is
  fetched; otherwise the release's copies (the manifest's `vc_runtime`) are downloaded into
  the game folder. A failure is logged and the game starts anyway. Updates never download
  them: they are not in `files` or `install`, so launchers from before this (which download
  every `files` entry) don't get them either. `RINKSIDE_SYSTEM32` replaces the System32
  folder looked in (tests). E2E: `scripts/launcher_vc_runtime_test.mjs`.
- Game exit: `note_game_exit` logs the exit code. A loader failure (`0xC0000142`,
  `0xC0000135`, `0xC000007B`, `0xC0000139`: the game never ran, so no game log or crash
  report) also logs the DLL list and shows a notice pointing at Report a problem.
  On Windows, `0xC0000142` and `0xC0000135` also trigger exactly one diagnostic retry
  (`launch_diagnosis.rs`): the same executable, arguments, directory and environment under
  `CreateProcessW`'s `DEBUG_ONLY_THIS_PROCESS`. Windows tells a debugger nothing about a failed
  `DLL_PROCESS_ATTACH`, so each loaded DLL's entry point gets a one-shot `int3`: the loader runs
  entry points one at a time, and the last one reached ("DLL init: ...") before the exit is the
  DLL that failed. `launcher.log` gets a block with the DLL loads/unloads in order (path, version,
  size), the DLL inits, debug strings, exceptions with their module, the exit code and
  `failing DLL: <path> (version, size)`; the notice names it. (The last DLL *loaded* is logged too,
  but only as a clue: a failing DLL's own dependencies load after it.) Other exceptions go to the
  game. After 15 s a retry that runs restores every entry point not reached yet and detaches,
  and the game keeps running ("the second start worked"). Report a problem includes the block
  (a report asked for during the diagnosis waits for it). E2E: `scripts/launcher_report_test.mjs`
  (a DLL whose DllMain returns FALSE, printing nothing; a second start that works). Its three
  "window failure" checks fail on Windows 11 26200 with this WebView2 runtime on master too: a
  missing `WEBVIEW2_BROWSER_EXECUTABLE_FOLDER` no longer fails the window (2026-11-29).
- Window failure (`main.rs` `window_failed`, e.g. no WebView2 runtime): logs it, sends a
  report with `launcher.log` right away when there is a session token, and shows a Windows
  message box with the log path. E2E: `scripts/launcher_report_test.mjs` (a real
  `0xC0000142` from `scripts/launcher_report_e2e`, and a bogus
  `WEBVIEW2_BROWSER_EXECUTABLE_FOLDER`).
- Settings lists the microphones (a PowerShell run on Windows) once per visit to the page.
- Rosters/pictures: `sync_rosters_now`, `start_art_sync`, `apply_pack_choices` (defers
  while the game runs or downloads write; `classic_rosters` removes both pack types).
- Settings: `set_graphic(key, index)` writes `nhl_enhancements.ini` keys: `fps_cap`
  (caps `[0, 60, 120, 144, 165, 240, -1]`: 0 game's own 30/60, -1 uncapped),
  `display_mode` (0/1/2) and `fullscreen`, `window_width`/`window_height`
  (1280x720 ... 3840x2160), `render` (720p/1080p/1440p: `render_1080p` + `supersampling`), `ffx_effect`
  (`bilinear`/`fsr`/`cas`), `anisotropic`, `fxaa`; voice: `voice`, `voice_input_device`.
  Controller: `pad_ls_sens`/`pad_rs_sens` (x100), `pad_ls_antidz`/`pad_rs_antidz`,
  `pad_ls_outer`/`pad_rs_outer`, `pad_ls_curve`/`pad_rs_curve`, `pad_remap`,
  `pad_rumble`, `pad_mute_p2` (meanings: src/pad_tuning.h). Settings > Controller >
  Advanced controller settings (Open expands the panel in place) saves each change at once
  through `set_controller {values: {key: value, ...}}` (a preset is one save; out-of-range
  values are skipped) and answers with the refreshed view. The view carries `pad_values`
  (every integer key, defaults when unset), `pad_remap`, `pad_mute_p2`. Sliders save on
  release. E2E: `node scripts/launcher_controller_test.mjs <rinkside.exe> <run dir>`
  (WebView2 over DevTools, throwaway install, screenshots in both themes; also wheels a
  remap dropdown to its last option with real mouse input). Launcher dropdowns close when the
  page scrolls but not when their own list scrolls (app.js `Select`; `.menu` has
  `overscroll-behavior: contain`).
  Re-read every 2 s because the F1 menu edits the same file. Takes effect on next game start.
- Linux runner settings: `runner`, `proton_dir`, `set_runner`, `runner_note`.
- Friends: polled every 15 s while the list is open, 60 s otherwise (`poll_friends`);
  `/api/lobbies` every 15 s on Play (8 s on Lobbies); profile loaded on Profile/Play.
- Discord: `discord_flow` posts `/api/discord/start {mode: login|link|reset}`, opens the
  returned `https://discord.com/...` URL (anything else is rejected), polls
  `/api/discord/poll` every 1.5 s for up to 10 minutes. Status 499 = cancelled.
- Staging (dev accounts): `/api/staging` reveals the staging URL; `set_staging` signs in
  to staging via `/api/auth/main` with the main session, `Config::switch_to_staging`; going
  back calls `switch_to_main` and updates (the staging build is replaced by the public one).
- Env var `NHLLAUNCHER_DEMO=1` (also `signedout`, `unlinked`, `discordwait` modes in
  `app.rs::demo`) fills every page with sample data; `NHLLAUNCHER_PREVIEW_MAC=1` shows the Mac
  pages anywhere. The UI also renders in a browser given `window.RS_PREVIEW`.

#### `src/installer.rs`, `jobs.rs`, `profile.rs`, `view.rs`
As in the table above. `profile.rs` ranks: rating >=1500 Hall of Fame, >=1300 All-Star,
>=1100 Starter, >=900 Prospect, else Rookie ("match server's thresholds"); rank
"Unranked" means still in placement games.

#### `ui/`
`index.html` (pages as `<section class="page" data-page=...>`), `app.js` (one IIFE; drawing
code only, "decides nothing the Rust side should"), `styles.css`, `theme-boot.js` (applies
the stored theme from `localStorage` key `rs-theme` before first paint and adds a `linux`
class), `assets/` (`logo.svg`, `logo.png`, `wordmark.png`, one PNG per rank badge:
`rookie`, `prospect`, `starter`, `all-star`, `hall-of-fame`), `assets/fonts/Archivo.ttf` (SIL OFL).

### Crate `rinkside-setup` (`crates/setup`)

Tauri 2 app, 640x560 fixed window, same look. `main.rs`: `View{screen: form|working|installed,
folder, desktop_shortcut, menu_shortcut, menu_label, installed_at, status, progress (0..1), error, theme}`; actions `folder`,
`desktop`, `menu`, `browse`, `install`, `cancel`, `show_form`, `open_installed`.
`RINKSIDE_SETUP_SCREEN=form|working|installed|error` shows a sample screen. If a launcher is
already recorded, shows "installed" with an Open button. On success it starts the launcher
(`launch::start_detached`) and quits. Window files in `crates/setup/ui/`: `index.html`,
`setup.js` (draws the `state` event, sends `call(action, args)`), `setup.css`, `boot.js`
(pre-paint, adds the `linux` class).

`install.rs`:
- `download_url()`: `<server>/updates/download/RinkSide.zip` (Windows) or
  `RinkSide-linux.tar.gz`; server is `option_env!("RINKSIDE_SERVER")` at build time or
  `DEFAULT_SERVER`.
- `default_folder`, `folder_for_pick` (adds a `RinkSide` subfolder unless the picked folder
  already is one or holds the launcher).
- `install`: refuses macOS; write-tests the folder; downloads into a private temp dir
  (`tempfile`, prefix `RinkSide-Setup-`) with progress to 900/1000; unpacks (zip on Windows,
  tar.gz with permissions on Linux) at 920; finds the folder containing the launcher
  (the archive holds one `RinkSide-<version>` folder) and copies it over the install folder;
  records `setup.json`; adds shortcuts (Windows `.lnk` via `mslnk` on Desktop and Start menu
  Programs; Linux `rinkside.desktop` in applications and Desktop, icon `rinkside.png` beside
  the launcher).

## Updates (launcher self-update)

Code: `crates/core/src/updater.rs`. Publisher: `tools/deploy/publish_update.ps1`.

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

Code: `crates/core/src/packs.rs`. Pack makers: `tools/roster_pack.py`,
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
`tools\rinkside-rs\target\release`; without it, the C++ `RinkSide.exe`, `SDL3.dll`, packager and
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
Params `-Version`, `-Stage`, `-LinuxBin` (`tools\rinkside-rs\target\linux`), `-OutDir`.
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
programs with `tools\rinkside-rs\build.ps1`; delete older `out\release` content; run
`package_online.ps1 -Rust`; unless `-NoPublish`, run `publish_update.ps1` with the zip and setup.
GitHub: `.github/workflows/release.yml` runs it on a self-hosted Windows runner (label
`nhl-release`) on a `v*` tag push or manual dispatch, then creates/updates the GitHub release with
`RinkSide-Setup.exe` and the zip; its `linux` job builds the Linux programs on Ubuntu 22.04 and
attaches `rinkside-linux.tar.gz` (the whole `target/linux` folder: both AppImages and
`nhl-legacy-builder`). Publishing the Linux update is manual:
`package_linux.ps1` then `publish_update.ps1 -Platform linux` (see `tools/rinkside-rs/README.md`).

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

## Build scripts: `tools/rinkside-rs/crates/{launcher,setup}/build.rs`

Both files are identical and contain only `fn main() { tauri_build::build(); }`. They are the Cargo build scripts of the `launcher` and `setup` Tauri crates; `tauri-build` is a `[build-dependencies]` entry in each crate's `Cargo.toml` (workspace-inherited). `tauri_build::build()` is the standard Tauri step that processes `tauri.conf.json` (and the platform override `tauri.linux.conf.json`), the `capabilities/` folder and the `icons/` folder at compile time, so the crate's `tauri::generate_context!` call works. No custom logic, env vars or flags live in either file. Edit them only if a crate needs non-default Tauri build attributes (inferred).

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
- Keep `tools/rinkside-rs/Cargo.toml`, `crates/launcher/tauri.conf.json` and
  `crates/setup/tauri.conf.json` versions (all `0.9.0`) in step (inferred: the release version
  shown in the launcher comes from `payload/manifest.toml`, not these).

## Related docs

- [architecture.md](architecture.md), [build-and-sdk.md](build-and-sdk.md)
- [online/client-online.md](online/client-online.md): what the game does with the `NHL_*` variables
- [servers/matchserver.md](servers/matchserver.md): the HTTP API and `/updates`, `/rosters` hosting
- [servers/zamboni.md](servers/zamboni.md): `rinkside-node`
- [tools/python-tools.md](tools/python-tools.md): `roster_pack.py`, `art_pack.py`
- [workflows/deploy-and-operations.md](workflows/deploy-and-operations.md)
- [game/frontend-and-assets.md](game/frontend-and-assets.md): `_compiled` / `_mods` loose tree
