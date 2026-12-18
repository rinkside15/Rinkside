# Compile the relay tick clock tests against the installed .NET 8 runtime and run them.
# -Bench instead runs the old and new clocks under load with each GC setting (about 3 minutes).
param([switch]$Bench, [int]$Clocks = 50, [int]$Seconds = 20, [int]$Loaders = 4,
    [string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-tick-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Collections',
    'System.Linq', 'System.Threading', 'System.Threading.Thread', 'System.Threading.Tasks',
    'System.Diagnostics.Process', 'System.ComponentModel.Primitives', 'System.Runtime.InteropServices')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.Threading;' | Set-Content $globals
$assembly = Join-Path $build 'tests.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs $globals `
    (Join-Path $PSScriptRoot '../../online/zamboni/ZamboniDedicated/TickClock.cs') (Join-Path $PSScriptRoot 'test_tick_clock.cs') `
    (Join-Path $PSScriptRoot 'bench_tick_clock.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
if (!$Bench) {
    & dotnet $assembly
    if ($LASTEXITCODE -ne 0) { throw "Tick clock tests failed" }
    return
}
foreach ($gcServer in '0', '1') {
    $env:DOTNET_gcServer = $gcServer
    foreach ($latency in '', 'lowlatency') {
        foreach ($clock in 'old', 'new') {
            & dotnet $assembly bench $clock $Clocks $Seconds $Loaders $latency
            if ($LASTEXITCODE -ne 0) { throw "Tick clock benchmark failed" }
        }
    }
}
Remove-Item Env:DOTNET_gcServer
