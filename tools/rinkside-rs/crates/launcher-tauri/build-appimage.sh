#!/usr/bin/env bash
# Builds the Linux launcher as an AppImage: WebKitGTK, GTK and libsoup go
# inside it, so it runs on systems that don't have them (SteamOS, Bazzite KDE).
# What it still takes from the system is what every desktop has: glibc 2.35+,
# the graphics drivers (EGL/GLES), fontconfig, freetype and harfbuzz.
#
# Build on Ubuntu 22.04 (the oldest glibc it should run on), with:
#   apt install build-essential pkg-config file libfuse2 libwebkit2gtk-4.1-dev \
#     libsoup-3.0-dev libgtk-3-dev libayatana-appindicator3-dev librsvg2-dev \
#     libssl-dev libxdo-dev
#   cargo install tauri-cli --version "^2" --locked
#
# Out: target/appimage/rinkside, under the name the Linux release ships the
# launcher as (setup, desktop shortcuts and self-update look for that name).
set -euo pipefail
cd "$(dirname "$0")"

# linuxdeploy (an AppImage itself) runs without FUSE, as in containers and WSL,
# and walks PATH: keep WSL's Windows folders out of it.
export APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$(printf '%s' "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd: -)"

cargo tauri build --bundles appimage
image=$(ls -t target/release/bundle/appimage/*.AppImage | head -n1)
mkdir -p target/appimage
cp "$image" target/appimage/rinkside
chmod +x target/appimage/rinkside
echo "AppImage: $(pwd)/target/appimage/rinkside ($(du -h target/appimage/rinkside | cut -f1))"
