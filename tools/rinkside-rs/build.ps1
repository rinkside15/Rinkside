# Builds RinkSide in Rust (launcher, installer, setup) for release.
#
#   powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1 [-Linux] [-Wsl [-Distro kali-linux]]
#
# Windows programs land in tools\rinkside-rs\target\release (nhl-legacy-builder.exe,
# rinkside-setup.exe, and the old Slint rinkside.exe), and the launcher players
# get, the Tauri one, in crates\launcher-tauri\target\release\rinkside.exe.
# -Linux also builds the Linux programs and copies them to
# tools\rinkside-rs\target\linux.
#
# The Linux programs are cross-built from Windows with cargo-zigbuild against
# an old glibc ($LinuxGlibc), so they run on distros that aren't fully up to
# date (Ubuntu 20.04, Debian 11, SteamOS and newer). A build on a Linux PC
# would need that PC's glibc or newer. Needs: cargo install cargo-zigbuild,
# rustup target add x86_64-unknown-linux-gnu, and zig (on PATH, in
# CARGO_ZIGBUILD_ZIG_PATH, or pip install ziglang). Nothing else: X11, Wayland
# and fontconfig are loaded at run time.
#
# -Wsl builds in WSL instead (needs Rust 1.92+ and gcc there) and also runs the
# tests on Linux, but the programs then need the WSL distro's glibc or newer.
#
# The Linux launcher is the Tauri one (crates/launcher-tauri) as an AppImage:
# -Linux builds it in the Ubuntu 22.04 WSL distro $AppImageDistro (set up once
# with crates/launcher-tauri/wsl-setup.sh) and puts it in target\linux as
# rinkside, in place of the Slint launcher.
param(
    [switch]$Linux,
    [switch]$Wsl,
    [string]$Distro = "",
    [string]$LinuxGlibc = "2.31",
    [string]$AppImageDistro = "rinkside-jammy"
)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot

Push-Location $here
try {
    cargo build --release --workspace
    if ($LASTEXITCODE -ne 0) { throw "cargo build (Windows) failed" }
    cargo test --release --workspace -q
    if ($LASTEXITCODE -ne 0) { throw "cargo test (Windows) failed" }
} finally {
    Pop-Location
}
Write-Host "Windows: $here\target\release" -ForegroundColor Green

# The launcher players get is the Tauri one (its own workspace): on Windows it
# draws with the system's WebView2.
Push-Location (Join-Path $here "crates\launcher-tauri")
try {
    cargo build --release
    if ($LASTEXITCODE -ne 0) { throw "cargo build (Tauri launcher, Windows) failed" }
} finally {
    Pop-Location
}
Write-Host "Windows launcher: $here\crates\launcher-tauri\target\release\rinkside.exe" -ForegroundColor Green

if ($Linux -and -not $Wsl) {
    $out = Join-Path $here "target\linux"
    New-Item -ItemType Directory -Force $out | Out-Null
    if (-not $env:CARGO_ZIGBUILD_ZIG_PATH -and -not (Get-Command zig -ErrorAction SilentlyContinue)) {
        # The pip ziglang package's zig.
        $zig = python -c "import ziglang, os; print(os.path.join(os.path.dirname(ziglang.__file__), 'zig.exe'))" 2>$null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$zig")) { throw "zig not found: pip install ziglang, or put zig on PATH" }
        $env:CARGO_ZIGBUILD_ZIG_PATH = "$zig"
    }
    $target = "x86_64-unknown-linux-gnu"
    Push-Location $here
    try {
        # Its own target folder: the Windows and Linux build caches must not mix.
        cargo zigbuild --release --workspace --target "$target.$LinuxGlibc" --target-dir target\zig
        if ($LASTEXITCODE -ne 0) { throw "cargo zigbuild (Linux) failed" }
    } finally {
        Pop-Location
    }
    foreach ($name in "rinkside", "nhl-legacy-builder", "rinkside-setup") {
        $built = Join-Path $here "target\zig\$target"
        Copy-Item (Join-Path $built "release\$name") $out -Force
    }
    Write-Host "Linux (glibc $LinuxGlibc or newer): $out" -ForegroundColor Green
}

if ($Linux -and $Wsl) {
    # The workspace as WSL sees it (C:\x\y -> /mnt/c/x/y).
    $full = (Resolve-Path $here).Path
    $wslPath = "/mnt/" + $full.Substring(0, 1).ToLower() + $full.Substring(2).Replace('\', '/')
    $out = Join-Path $here "target\linux"
    New-Item -ItemType Directory -Force $out | Out-Null
    $outWsl = "$wslPath/target/linux"
    # Its own target folder in the Linux home: building on /mnt/c is slow and the
    # Windows and Linux build caches must not mix.
    $script = "set -e; cd '$wslPath'; export CARGO_TARGET_DIR=`$HOME/rinkside-target; " +
              "cargo build --release --workspace; cargo test --release --workspace -q; " +
              "cp `$CARGO_TARGET_DIR/release/rinkside `$CARGO_TARGET_DIR/release/nhl-legacy-builder `$CARGO_TARGET_DIR/release/rinkside-setup '$outWsl/'"
    $wslArgs = @()
    if ($Distro) { $wslArgs += @("-d", $Distro) }
    # --exec: no outer shell, which would expand $CARGO_TARGET_DIR before bash sets it.
    wsl @wslArgs --exec bash -lc $script
    if ($LASTEXITCODE -ne 0) { throw "the Linux build in WSL failed" }
    Write-Host "Linux: $out" -ForegroundColor Green
}

if ($Linux) {
    # The launcher AppImage, built on Ubuntu 22.04 (glibc 2.35, the oldest it runs on).
    $out = Join-Path $here "target\linux"
    $full = (Resolve-Path $here).Path
    $wslPath = "/mnt/" + $full.Substring(0, 1).ToLower() + $full.Substring(2).Replace('\', '/')
    # A copy in the Linux home: building on /mnt/c is slow, and the Windows and
    # Linux build caches must not mix.
    $script = "set -e; . `$HOME/.cargo/env; mkdir -p `$HOME/rinkside-appimage; " +
              "rsync -a --delete --exclude target --exclude gen '$wslPath/' `$HOME/rinkside-appimage/rinkside-rs/; " +
              "bash `$HOME/rinkside-appimage/rinkside-rs/crates/launcher-tauri/build-appimage.sh; " +
              "cp `$HOME/rinkside-appimage/rinkside-rs/crates/launcher-tauri/target/appimage/rinkside '$wslPath/target/linux/rinkside'"
    wsl -d $AppImageDistro --exec bash -c $script
    if ($LASTEXITCODE -ne 0) { throw "the launcher AppImage build in WSL ($AppImageDistro) failed: set it up with crates/launcher-tauri/wsl-setup.sh" }
    Write-Host "Linux launcher (AppImage): $out\rinkside" -ForegroundColor Green
}
