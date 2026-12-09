param(
  [Parameter(Mandatory=$true)][string]$GameRoot,
  [string]$Compiler = 'clang++.exe',
  [string]$BuildDir = 'out/build/win-amd64-vk-ffx'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$resources = Join-Path (Join-Path $repo $BuildDir) 'CMakeFiles/nhllegacy.dir/modern_team_logos.rc.res'
if (!(Test-Path -LiteralPath $resources)) { throw 'Build the game first to compile its embedded PNG resources.' }
$out = Join-Path $env:TEMP ('rinkside-modern-art-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $out 'rex') -Force | Out-Null
@'
#pragma once
#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
'@ | Set-Content -LiteralPath (Join-Path $out 'rex/logging.h') -Encoding ASCII
$exe = Join-Path $out 'modern-art-test.exe'
& $Compiler -std=c++20 -O0 -UNDEBUG -I $out (Join-Path $PSScriptRoot 'test_modern_team_assets.cpp') $resources -lole32 -lwindowscodecs -o $exe
if ($LASTEXITCODE) { throw 'Modern art test compilation failed' }
& $exe (Join-Path $GameRoot '_compiled') (Join-Path $out 'cache')
if ($LASTEXITCODE) { throw 'Modern art verification failed' }
Write-Output "Test artifacts: $out"
