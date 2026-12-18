# Compile the isolated relay tests (lobby fragment grouping, port pool)
# against the installed .NET 8 runtime. No NuGet packages, SDK, Blaze dependencies or network.
# -Off runs the lobby case as the relay forwards with grouping off; it must fail.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe", [switch]$Off)
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-relay-net-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Collections', 'System.Linq')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.Collections.Generic;' | Set-Content $globals
$assembly = Join-Path $build 'tests.dll'
$zamboni = Join-Path $PSScriptRoot '../../online/zamboni'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs $globals `
    (Join-Path $zamboni 'ZamboniDedicated/Protocol/LobbyFragmentGrouper.cs') (Join-Path $zamboni 'ZamboniDedicated/Protocol/RttEstimator.cs') (Join-Path $zamboni 'ZamboniDedicated/Protocol/LoadDeadline.cs') `
    (Join-Path $zamboni 'ZamboniGameServerProvider/PortPool.cs') (Join-Path $PSScriptRoot 'test_relay_net.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
& dotnet $assembly $(if ($Off) { 'off' })
if ($LASTEXITCODE -ne 0) { throw "Relay net tests failed" }
