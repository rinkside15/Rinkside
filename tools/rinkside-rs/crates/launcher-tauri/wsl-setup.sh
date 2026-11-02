#!/usr/bin/env bash
# One time, as root: makes an Ubuntu 22.04 system (a WSL distro on the release
# PC) ready to build the launcher AppImage with build-appimage.sh.
#   wsl --install -d Ubuntu-22.04 --name rinkside-jammy   (or import a 22.04 rootfs)
#   wsl -d rinkside-jammy -u root --exec bash crates/launcher-tauri/wsl-setup.sh
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends ca-certificates curl rsync file pkg-config build-essential libfuse2 \
  libwebkit2gtk-4.1-dev libsoup-3.0-dev libgtk-3-dev libayatana-appindicator3-dev librsvg2-dev libssl-dev libxdo-dev
if ! command -v cargo >/dev/null && [ ! -x "$HOME/.cargo/bin/cargo" ]; then
  curl -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal --default-toolchain stable
fi
. "$HOME/.cargo/env"
cargo install tauri-cli --version "^2" --locked
rustc --version
cargo tauri --version
