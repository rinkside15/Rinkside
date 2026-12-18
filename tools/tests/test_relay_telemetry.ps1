# Compile the relay (ZamboniDedicated) with the relay telemetry tests against the installed .NET 8
# runtime and run them: a relay on loopback ports, no Blaze server, credentials or network.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$nlog = Join-Path $env:USERPROFILE '.nuget\packages\nlog\6.2.0\lib\netstandard2.0\NLog.dll'
if (!(Test-Path -LiteralPath $nlog)) { throw "Requires NLog 6.2.0 in the NuGet cache (dotnet restore the relay once)" }
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-relay-telemetry-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
# Every managed reference assembly of the runtime (the relay uses sockets, JSON, threads, LINQ).
$refs = Get-ChildItem -LiteralPath $runtimeRoot -Filter '*.dll' |
    Where-Object { $_.Name -match '^(System\.|Microsoft\.Win32\.Primitives|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' } |
    ForEach-Object { '/r:' + $_.FullName }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.Collections.Generic; global using System.IO; global using System.Linq; global using System.Threading; global using System.Threading.Tasks;' | Set-Content $globals
$relay = Join-Path $PSScriptRoot '../../online/zamboni\ZamboniDedicated'
$sources = Get-ChildItem -LiteralPath $relay -Recurse -Filter '*.cs' |
    Where-Object { $_.FullName -notmatch '\\(obj|bin)\\' } | ForEach-Object { $_.FullName }
$assembly = Join-Path $build 'tests.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe /main:RelayTelemetryTests "/out:$assembly" @refs "/r:$nlog" $globals `
    @sources (Join-Path $PSScriptRoot 'test_relay_telemetry.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
Copy-Item -LiteralPath $nlog -Destination $build
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
& dotnet $assembly
if ($LASTEXITCODE -ne 0) { throw "Relay telemetry tests failed" }
# Same tests on the precise tick clock, which sets the deadline the input offsets are measured against.
$env:NHL_DEDICATED_TICKCLOCK = '1'
try { & dotnet $assembly } finally { Remove-Item Env:NHL_DEDICATED_TICKCLOCK }
if ($LASTEXITCODE -ne 0) { throw "Relay telemetry tests failed with the tick clock" }
