param([string]$Compiler = 'clang++.exe', [switch]$Live)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-schedule-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path (Join-Path $out 'rex') -Force | Out-Null
# The production source is compiled unchanged, with only host logging stubbed.
@'
#pragma once
#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
'@ | Set-Content -LiteralPath (Join-Path $out 'rex/logging.h') -Encoding ASCII
$vendor = Join-Path $repo 'third_party/rexglue-sdk/thirdparty/tomlplusplus/vendor'
$exe = Join-Path $out 'schedule-test.exe'
& $Compiler -std=c++20 -O0 -UNDEBUG -Wno-deprecated-declarations -Wno-deprecated-literal-operator -I $out -I $vendor (Join-Path $PSScriptRoot 'test_favorite_schedule.cpp') -lwinhttp -o $exe
if ($LASTEXITCODE) { throw 'Schedule test compilation failed' }
& $exe
if ($LASTEXITCODE) { throw 'Schedule parser tests failed' }
if ($Live) {
  foreach ($club in @('ANA', 'TOR', 'SEA', 'VGK', 'UTA')) {
    $cache = Join-Path $out $club
    & $exe $cache $club
    if ($LASTEXITCODE) { throw "Live request failed: $club" }
    $oldOffline = $env:NHL_SCHEDULE_OFFLINE
    try {
      $env:NHL_SCHEDULE_OFFLINE = '1'
      & $exe $cache $club
      if ($LASTEXITCODE) { throw "Offline cache failed: $club" }
    } finally {
      $env:NHL_SCHEDULE_OFFLINE = $oldOffline
    }
  }
}
Write-Output "Test artifacts: $out"
