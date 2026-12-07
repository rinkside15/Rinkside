param([string]$Compiler = 'clang++.exe')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $env:TEMP ('rinkside-det-log2-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out -Force | Out-Null
$exe = Join-Path $out 'det-log2-test.exe'
$rows = Join-Path $out 'rows.txt'
& $Compiler -std=c++20 -O2 -D_CRT_SECURE_NO_WARNINGS -I $repo (Join-Path $PSScriptRoot 'test_det_log2.cpp') -o $exe
if ($LASTEXITCODE) { throw 'det log2 test compilation failed' }
& $exe $rows
if ($LASTEXITCODE) { throw 'det log2 scan failed' }
& python -I (Join-Path $PSScriptRoot 'test_det_log2.py') $rows
if ($LASTEXITCODE) { throw 'det log2 reference check failed' }
Write-Output "Test artifacts: $out"
