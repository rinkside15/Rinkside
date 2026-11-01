# Builds RinkSide in Rust (launcher, installer, setup) for release.
#
#   powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1 [-Linux] [-Wsl [-Distro kali-linux]]
#
# Windows programs land in tools\rinkside-rs\target\release (rinkside.exe,
# nhl-legacy-builder.exe, rinkside-setup.exe). -Linux also builds the Linux
# programs and copies them to tools\rinkside-rs\target\linux.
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
param(
    [switch]$Linux,
    [switch]$Wsl,
    [string]$Distro = "",
    [string]$LinuxGlibc = "2.31"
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
# The launcher players get on Windows: the Tauri one (its own workspace,
# crates\launcher-tauri\target\release\rinkside.exe; release\package_online.ps1 ships it).
Push-Location (Join-Path $here "crates\launcher-tauri")
try {
    cargo build --release
    if ($LASTEXITCODE -ne 0) { throw "cargo build (Tauri launcher) failed" }
} finally {
    Pop-Location
}
Write-Host "Windows: $here\target\release" -ForegroundColor Green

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
