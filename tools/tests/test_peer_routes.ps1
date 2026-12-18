# Tiny real-UDP routing regression; no game, audio, GPU, services or packages.
param([string]$Out = "$PSScriptRoot/../../out/peer-routes")
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).Path
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (!(Test-Path -LiteralPath $vcvars)) { throw 'Requires Visual Studio 2022 C++ Build Tools' }
$source = Join-Path $PSScriptRoot 'test_peer_routes.cpp'
$exe = Join-Path $Out 'peer-routes.exe'
$obj = Join-Path $Out 'peer-routes.obj'
$savedCompilerPath = $env:Path
try {
    # Some developer PATH entries contain stray quotes that break vcvars64.cmd.
    $env:Path = $env:Path.Replace('"', '')
    & "$env:SystemRoot/System32/cmd.exe" /d /c "call `"$vcvars`" >nul && cl /nologo /EHsc /std:c++17 /Od `"$source`" /Fe:`"$exe`" /Fo:`"$obj`"" 2>&1 | Tee-Object -FilePath (Join-Path $Out 'compile.txt')
} finally {
    $env:Path = $savedCompilerPath
}
if ($LASTEXITCODE -ne 0) { throw 'Peer routing test compilation failed' }
Get-FileHash -Algorithm SHA256 -LiteralPath $source, (Join-Path $PSScriptRoot '../../online/client/network/peer_address.h'), (Join-Path $PSScriptRoot '../../online/client/network/datagrams.cpp'), $exe |
    Select-Object Path, Hash | Export-Csv -NoTypeInformation -Path (Join-Path $Out 'sha256.csv')
& $exe 2>&1 | Tee-Object -FilePath (Join-Path $Out 'result.txt')
if ($LASTEXITCODE -ne 0) { throw 'Peer routing UDP regression failed' }
