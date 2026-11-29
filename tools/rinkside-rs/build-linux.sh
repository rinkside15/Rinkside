#!/usr/bin/env bash
# Builds RinkSide's Linux programs into target/linux:
#   rinkside            the launcher, an AppImage
#   rinkside-setup      the setup, an AppImage
#   nhl-legacy-builder  the installer the launcher runs (no window)
# The AppImages carry WebKitGTK, GTK and libsoup, so they run on systems that
# don't have them (SteamOS, Bazzite). What they still take from the system is
# what every desktop has: glibc 2.35+, the graphics drivers (EGL/GLES),
# fontconfig, freetype and harfbuzz.
#
# Build on Ubuntu 22.04 (the oldest glibc they should run on); wsl-setup.sh
# installs what it needs.
set -euo pipefail
cd "$(dirname "$0")"

# linuxdeploy (an AppImage itself) runs without FUSE, as in containers and WSL,
# and walks PATH: keep WSL's Windows folders out of it.
export APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$(printf '%s' "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd: -)"

# Dependencies' source paths end up in the programs (panic messages): name
# the Cargo home "cargo" there, not the build account's home folder.
export CARGO_ENCODED_RUSTFLAGS="--remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}=cargo"

cargo build --release -p nhl-legacy-builder
cargo test --release --workspace -q
mkdir -p target/linux
# Each bundle step clears the AppImage folder: copy each out as it's made.
(cd crates/launcher && cargo tauri build --bundles appimage)
cp target/release/bundle/appimage/RinkSide_*.AppImage target/linux/rinkside
(cd crates/setup && cargo tauri build --bundles appimage)
cp "target/release/bundle/appimage/RinkSide Setup_"*.AppImage target/linux/rinkside-setup
cp target/release/nhl-legacy-builder target/linux/nhl-legacy-builder
chmod +x target/linux/*
ls -l target/linux
