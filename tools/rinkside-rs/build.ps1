# Builds RinkSide in Rust (launcher, installer, setup) for release.
#
#   powershell -ExecutionPolicy Bypass -File tools\rinkside-rs\build.ps1 [-Linux] [-Distro kali-linux]
#
# Windows programs land in tools\rinkside-rs\target\release (rinkside.exe,
# nhl-legacy-builder.exe, rinkside-setup.exe). -Linux also builds the Linux
# programs in WSL and copies them to tools\rinkside-rs\target\linux (WSL needs
# Rust 1.92+ and gcc; nothing else, fontconfig is loaded at run time).
param(
    [switch]$Linux,
    [string]$Distro = ""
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

if ($Linux) {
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
