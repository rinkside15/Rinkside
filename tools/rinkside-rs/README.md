# RinkSide in Rust

The RinkSide launcher, its setup program and the game installer, written in
Rust, for **Windows and Linux**. The launcher players get is the Tauri one
(`crates/launcher-tauri`, see below); the setup has a [Slint](https://slint.dev)
interface.
They replace the C++ versions (`tools/launcher`, `tools/setup`,
`tools/packager`), which still build alongside for now.

| Program | What it does |
|---|---|
| `rinkside` (`RinkSide.exe`) | The launcher: install the game from your own disc, play online, profile, friends, settings, self-updates |
| `nhl-legacy-builder` | The installer the launcher runs: checks the disc image, copies the game off it, lays down the port, unpacks the archives. Same commands and output as the C++ one |
| `rinkside-setup` (`RinkSide-Setup.exe`) | The one file players share: downloads RinkSide into a folder they choose, adds shortcuts, opens it |

## Layout

```
crates/core      shared: settings (launcher.json), server API, roster and picture
                 packs, updates, the game's settings file, starting the game
crates/builder   nhl-legacy-builder, with its own XDVDFS (.iso) reader
crates/launcher-tauri  the launcher players get (Tauri 2, its own workspace)
crates/launcher  the old Slint launcher; ui/*.slint is the interface
crates/setup     the setup; ui/setup.slint, in the Tauri launcher's look
```

## Building

```powershell
powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1          # Windows
powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1 -Linux   # also Linux
```

Rust 1.92 or newer. The Linux programs are cross-built from Windows with
[cargo-zigbuild](https://github.com/rust-cross/cargo-zigbuild) against glibc
2.31, so they run on Ubuntu 20.04, Debian 11, SteamOS and anything newer (not
only on up-to-date distros). Setup: `cargo install cargo-zigbuild`,
`rustup target add x86_64-unknown-linux-gnu` and `pip install ziglang`.
`-LinuxGlibc 2.28` picks another floor; `-Linux -Wsl` builds in WSL instead
and runs the tests there, but then needs that distro's glibc. X11, Wayland
and fontconfig are loaded when the program starts, so no `-dev` packages are
needed to build.

The Linux launcher is the Tauri one, as an AppImage (see below). `-Linux`
builds it in the Ubuntu 22.04 WSL distro `rinkside-jammy` (`-AppImageDistro`
picks another) and puts it in `target\linux` as `rinkside`, in place of the
Slint launcher. Set that distro up once with
`crates/launcher-tauri/wsl-setup.sh`. `release\package_linux.ps1` refuses a
`rinkside` that isn't an AppImage. The `rinkside-linux-appimage` CI artifact
can stand in for the WSL build.

Programs: `target\release` (Windows) and `target\linux` (Linux).

## Packaging and publishing

```powershell
# Windows release with the Rust programs
powershell -ExecutionPolicy Bypass -File release\package_online.ps1 -Version 0.9.0 -BasePayload <old payload> -Rust
# Linux release from it
powershell -ExecutionPolicy Bypass -File release\package_linux.ps1 -Version 0.9.0
# Publish each
powershell -ExecutionPolicy Bypass -File tools\deploy\publish_update.ps1 -Version 0.9.0 -Zip out\release\RinkSide-0.9.0.zip -Setup out\release\RinkSide-Setup.exe
powershell -ExecutionPolicy Bypass -File tools\deploy\publish_update.ps1 -Version 0.9.0 -Platform linux -Zip out\release\RinkSide-0.9.0-linux.tar.gz -Setup out\release\rinkside-setup-linux
```

Windows launchers update from `/updates/manifest.json`, Linux ones from
`/updates/linux/manifest.json`. The setup downloads
`/updates/download/RinkSide.zip` or `/updates/download/RinkSide-linux.tar.gz`.

## Linux

The game stays a Windows program. The launcher runs it through the newest
Steam Proton it finds (numbered releases ahead of Experimental, including
GE-Proton in `compatibilitytools.d` and other Steam libraries), or the system
`wine`. Settings > Linux picks another one. The prefix lives in
`~/.local/share/RinkSide/prefix`; settings and saves in
`~/.config/NHLLegacyOnline` (owner-only, it holds the session).

The installer runs natively. Only its last step, unpacking the game's `.big`
archives, uses the Windows unpacker through the same Proton or wine, unless the
payload carries native `extract_big_cli` and `quickbms` builds.

## Design review

- `NHLLAUNCHER_SHOT=<file.png> NHLLAUNCHER_TAB=<page> NHLLAUNCHER_QUIT_AFTER_SHOT=1` saves the launcher window and closes it.
- `NHLLAUNCHER_DEMO=1` fills every page with sample data (no server or install needed).
- `RINKSIDE_SETUP_SHOT=<file.png>` does the same for the setup.

## Tauri launcher

`crates/launcher-tauri` is the launcher both releases ship, on Tauri 2, with an HTML/CSS/JS
interface in its `ui/` folder drawn like the website's poster wall, a Light /
Dark / System theme (Settings > Appearance, saved as `theme` in launcher.json),
and animated controls. All the behavior is the Slint launcher's, on the same
`rinkside-core`. It has its own Cargo workspace, so the Slint programs and their
Linux build don't need WebKitGTK.

```
cd crates/launcher-tauri
cargo build --release          # target/release/rinkside(.exe)
```

- Windows: uses the system WebView2 (part of Windows 10 and 11).
- Linux: ships as an AppImage (`crates/launcher-tauri/build-appimage.sh`, built
  on Ubuntu 22.04; CI builds it too). WebKitGTK, GTK and libsoup are inside it,
  so it runs on SteamOS and Bazzite, which don't have them. From the system it
  takes glibc 2.35+, the graphics drivers, fontconfig, freetype and harfbuzz,
  which every desktop has. The file is named `rinkside`, the name setup,
  shortcuts and self-update use. A plain `cargo build` needs the `-dev`
  packages of `webkit2gtk-4.1` and `libsoup-3.0`, and the result needs them
  installed to run.
- macOS: builds on a Mac only.
- `NHLLAUNCHER_DEMO=1` and `NHLLAUNCHER_TAB=<page>` work as in the Slint one.
  No screenshot hook: the `ui/` folder renders in any Chromium browser given a
  stand-in for `window.__TAURI__` (`window.RS_PREVIEW`, see the top of `app.js`).

## License note

Slint is used under its royalty-free desktop license, which asks for
attribution: the launcher's Settings > About shows the "Made with Slint" badge.
