# Real UDP relay regression. Keeps the compiled runner, transcript and tick logs in -Out.
param(
    [string]$Out = (Join-Path $PSScriptRoot '../../out/sync-departures'),
    [string]$Compiler = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe'
)
$ErrorActionPreference = 'Stop'
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw 'Requires .NET 8 runtime and Visual Studio C# compiler' }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$nlog = Join-Path $env:USERPROFILE '.nuget/packages/nlog/6.2.0/lib/netstandard2.0/NLog.dll'
if (!(Test-Path -LiteralPath $nlog)) { throw 'Requires NLog 6.2.0 in the NuGet cache' }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).Path
$refs = Get-ChildItem -LiteralPath $runtimeRoot -Filter '*.dll' |
    Where-Object { $_.Name -match '^(System\.|Microsoft\.Win32\.Primitives|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' } |
    ForEach-Object { '/r:' + $_.FullName }
$globals = Join-Path $Out 'GlobalUsings.cs'
'global using System; global using System.Collections.Generic; global using System.IO; global using System.Linq; global using System.Threading; global using System.Threading.Tasks;' | Set-Content $globals
$sources = Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '../../online/zamboni/ZamboniDedicated') -Recurse -Filter '*.cs' |
    Where-Object { $_.FullName -notmatch '\\(obj|bin)\\' } | ForEach-Object { $_.FullName }
$assembly = Join-Path $Out 'tests.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe /main:SyncDepartures "/out:$assembly" @refs "/r:$nlog" $globals @sources (Join-Path $PSScriptRoot 'test_sync_departures.cs')
if ($LASTEXITCODE -ne 0) { throw 'Relay regression compilation failed' }
Copy-Item -LiteralPath $nlog -Destination $Out -Force
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $Out 'tests.runtimeconfig.json')
$names = @('NHL_DEDICATED_TICKLOG', 'NHL_DEDICATED_TICKCLOCK', 'NHL_DEDICATED_LAGKICK')
$saved = @{}
foreach ($name in $names) { $saved[$name] = [Environment]::GetEnvironmentVariable($name) }
try {
    $env:NHL_DEDICATED_LAGKICK = 'vote'
    foreach ($mode in @('default', 'precise')) {
        $env:NHL_DEDICATED_TICKCLOCK = if ($mode -eq 'precise') { '1' } else { '0' }
        $env:NHL_DEDICATED_TICKLOG = Join-Path $Out $mode
        & dotnet $assembly 2>&1 | Tee-Object -FilePath (Join-Path $Out "$mode.txt")
        if ($LASTEXITCODE -ne 0) { throw "Relay departure regression failed ($mode)" }
    }
} finally {
    foreach ($name in $names) { [Environment]::SetEnvironmentVariable($name, $saved[$name]) }
}
