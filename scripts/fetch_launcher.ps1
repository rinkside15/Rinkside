# Fetches the RinkSide launcher, setup and installer sources a release ships
# (release/launcher.ref: repository and commit) into out\launcher-src, and with -Build
# builds them there (the launcher repository's own build.ps1). Prints the source folder;
# the Windows programs are then in <folder>\target\release, the Linux ones (-Linux) in
# <folder>\target\linux.
#
#   powershell -ExecutionPolicy Bypass -File scripts\fetch_launcher.ps1 [-Build [-Linux]]
#
# RINKSIDE_LAUNCHER_DIR = a local checkout to use instead (a launcher change not pushed
# yet); it is used as it is, and a warning says when it is not at the pinned commit.
param(
    [switch]$Build,
    [switch]$Linux
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot

$ref = @{}
foreach ($line in Get-Content (Join-Path $repo "release\launcher.ref")) {
    if ($line -match '^\s*([a-z]+)\s*=\s*(\S+)\s*$') { $ref[$Matches[1]] = $Matches[2] }
}
if (-not $ref.repo -or $ref.commit -notmatch '^[0-9a-f]{40}$') {
    throw "release\launcher.ref needs repo=<url> and commit=<40-digit sha>"
}

function Invoke-Git { & git.exe @args; if ($LASTEXITCODE) { throw "git $($args -join ' ') failed" } }

if ($env:RINKSIDE_LAUNCHER_DIR) {
    $src = (Resolve-Path $env:RINKSIDE_LAUNCHER_DIR).Path
    $head = (& git -C $src rev-parse HEAD 2>$null)
    if ($head -ne $ref.commit) {
        Write-Warning "RINKSIDE_LAUNCHER_DIR is at $head, not the pinned $($ref.commit) (release\launcher.ref)"
    }
} else {
    $src = Join-Path $repo "out\launcher-src"
    if (-not (Test-Path (Join-Path $src ".git"))) {
        New-Item -ItemType Directory -Force $src | Out-Null
        Invoke-Git -C $src init -q
        Invoke-Git -C $src remote add origin $ref.repo
    } else {
        Invoke-Git -C $src remote set-url origin $ref.repo
    }
    # One commit, not the history; target\ stays, so later builds are incremental.
    Invoke-Git -C $src fetch -q --depth 1 origin $ref.commit
    Invoke-Git -C $src checkout -q --force --detach FETCH_HEAD
    $head = (& git -C $src rev-parse HEAD)
    if ($head -ne $ref.commit) { throw "fetched $head, expected $($ref.commit)" }
}

if ($Build) {
    $env:Path = "$HOME\.cargo\bin;$env:Path"
    $buildArgs = @("-ExecutionPolicy", "Bypass", "-File", (Join-Path $src "build.ps1"))
    if ($Linux) { $buildArgs += "-Linux" }
    & powershell @buildArgs | Out-Host
    if ($LASTEXITCODE) { throw "launcher build failed ($src)" }
}
$src
