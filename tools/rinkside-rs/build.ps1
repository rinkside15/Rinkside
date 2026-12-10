# Builds RinkSide in Rust (launcher, setup, installer) for release.
#
#   powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1 [-Linux [-Distro rinkside-jammy]]
#
# Windows programs land in tools\rinkside-rs\target\release (rinkside.exe,
# rinkside-setup.exe, nhl-legacy-builder.exe). The launcher and setup are Tauri
# apps that draw with Windows' own WebView2.
#
# -Linux also builds the Linux programs (build-linux.sh: the launcher and setup
# as AppImages, and the installer) in the Ubuntu 22.04 WSL distro $Distro, set
# up once with wsl-setup.sh, and copies them to tools\rinkside-rs\target\linux.
# They run on glibc 2.35 and newer (Ubuntu 22.04, current SteamOS and Bazzite).
param(
    [switch]$Linux,
    [string]$Distro = "rinkside-jammy"
)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot

# Dependencies' source paths end up in the programs (panic messages): name
# the Cargo home "cargo" there, not the build account's home folder.
$cargoHome = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $HOME ".cargo" }
$env:CARGO_ENCODED_RUSTFLAGS = "--remap-path-prefix=$cargoHome=cargo"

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

if ($Linux) {
    $out = Join-Path $here "target\linux"
    New-Item -ItemType Directory -Force $out | Out-Null
    $full = (Resolve-Path $here).Path
    $wslPath = "/mnt/" + $full.Substring(0, 1).ToLower() + $full.Substring(2).Replace('\', '/')
    # A copy in the Linux home: building on /mnt/c is slow, and the Windows and
    # Linux build caches must not mix.
    # With it, the files the workspace's tests read from beside tools/rinkside-rs (the HUT
    # configs, the roster table descriptions and a roster save), in the same layout.
    $script = "set -e; . `$HOME/.cargo/env; mkdir -p `$HOME/rinkside-linux; " +
              "rsync -a --delete --exclude target --exclude gen '$wslPath/' `$HOME/rinkside-linux/rinkside-rs/; " +
              "mkdir -p `$HOME/rinkside-linux/zamboni/ZamboniUltimateTeam `$HOME/rinkside-linux/content/data; " +
              "cp '$wslPath/../zamboni/ZamboniUltimateTeam/'*.yml `$HOME/rinkside-linux/zamboni/ZamboniUltimateTeam/; " +
              "cp '$wslPath/../content/data/nhlng-roster-meta.xml' '$wslPath/../content/data/player_gear.SYS-DATA' `$HOME/rinkside-linux/content/data/; " +
              "bash `$HOME/rinkside-linux/rinkside-rs/build-linux.sh; " +
              "cp `$HOME/rinkside-linux/rinkside-rs/target/linux/* '$wslPath/target/linux/'"
    # --exec: no outer shell, which would expand $HOME before bash does.
    wsl -d $Distro --exec bash -c $script
    if ($LASTEXITCODE -ne 0) { throw "the Linux build in WSL ($Distro) failed (above; a new distro is set up with tools\rinkside-rs\wsl-setup.sh)" }
    Write-Host "Linux: $out" -ForegroundColor Green
}
