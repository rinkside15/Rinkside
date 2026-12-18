# Runs a build script through the build view: one fixed path (a junction) that
# points at the checkout being built, so every checkout compiles with the same
# paths and shares the compiler and ThinLTO caches (documentation/workflows/build-speed.md).
# A lock file keeps two builds from retargeting the view under each other; the
# OS drops the lock when this process exits, however it exits.
# Usage: build_view.ps1 <script.bat> [args...]
param([string]$Script)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$view = $env:RINKSIDE_BUILD_VIEW
if (-not $view) { $view = (Split-Path -Qualifier $repo) + '\rinkside-view' }
$env:RINKSIDE_IN_VIEW = '1'
$name = Split-Path -Leaf $Script
# 'off', or a script started through the view itself: build where we are.
if ($view -eq 'off' -or $repo -eq $view) {
  & cmd /c "`"$Script`" $args"
  exit $LASTEXITCODE
}

$lock = $null
$waited = $false
# A cold build takes ~9 min; an hour covers several queued builds.
$deadline = (Get-Date).AddMinutes(60)
while (-not $lock) {
  try { $lock = [IO.File]::Open("$view.lock", 'OpenOrCreate', 'ReadWrite', 'None') }
  catch [IO.IOException] {
    if ((Get-Date) -gt $deadline) { throw "[view] gave up after 60 min waiting for $view.lock" }
    if (-not $waited) { Write-Host "[view] waiting for another build using $view"; $waited = $true }
    Start-Sleep 2
  }
}
try {
  $item = Get-Item -LiteralPath $view -Force -ErrorAction SilentlyContinue
  if ($item -and $item.LinkType -ne 'Junction') { throw "[view] $view exists and is not a junction" }
  if (-not $item -or "$($item.Target)" -ne $repo) {
    # rmdir without /s removes only the junction, never the checkout it points at.
    if ($item) { cmd /c rmdir "`"$view`"" ; if ($LASTEXITCODE) { throw "[view] cannot remove $view" } }
    cmd /c mklink /J "`"$view`"" "`"$repo`"" | Out-Null
    if ($LASTEXITCODE) { throw "[view] cannot create $view" }
  }
  & cmd /c "`"$view\tools\build\$name`" $args"
  exit $LASTEXITCODE
} finally { $lock.Close() }
