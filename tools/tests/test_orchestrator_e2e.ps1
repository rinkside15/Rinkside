# End-to-end run of rinkside-node (the Rust orchestrator) with real managed ZamboniDedicated
# relays on loopback, driven through the ZProtocol.dll Blaze loads. Builds BlazeServer (which
# builds the relay) and rinkside-node, then compiles and runs tools/tests/test_orchestrator_e2e.cs.
# Then drives a second node over the node link against Blaze's NodeLink.cs (compiled in).
# Last, a drain deploy with two nodes, and a tick log shipped to the match server (Python).
# Uses TCP 47737, 47740, 47741 and 47870 and UDP 47600-47609 on 127.0.0.1.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
& dotnet build (Join-Path $PSScriptRoot '../../online/blazeserver/BlazeServer.csproj') -c Debug -nologo -v quiet
if ($LASTEXITCODE -ne 0) { throw "BlazeServer build failed" }
Push-Location (Join-Path $PSScriptRoot '../../online/rust')
try { & cargo build -p rinkside-node } finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw "rinkside-node build failed" }

$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-orchestrator-e2e-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$zprotocol = Join-Path $PSScriptRoot '../../online/blazeserver/bin/Debug/net8.0/ZProtocol.dll'
Copy-Item $zprotocol $build
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Text.Json', 'System.Linq',
    'System.Collections', 'System.Diagnostics.Process', 'System.ComponentModel.Primitives', 'System.Net.Sockets',
    'System.Net.Primitives', 'Microsoft.Win32.Primitives', 'System.Threading', 'System.Threading.Thread', 'System.Memory',
    'System.Threading.Tasks', 'System.Collections.Concurrent', 'System.Security.Cryptography', 'System.Runtime.Extensions', 'System.Text.Encoding.Extensions')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$assembly = Join-Path $build 'e2e.dll'
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.IO; global using System.Linq; global using System.Collections.Generic; global using System.Threading; global using System.Threading.Tasks;' | Set-Content $globals
$blaze = Join-Path $PSScriptRoot '../../online/blazeserver'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs "/r:$zprotocol" $globals `
    (Join-Path $blaze 'NodeLinkAuth.cs') (Join-Path $blaze 'NodeLink.cs') (Join-Path $blaze 'ServerFailures.cs') `
    (Join-Path $PSScriptRoot 'test_orchestrator_e2e.cs')
if ($LASTEXITCODE -ne 0) { throw "Harness compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'e2e.runtimeconfig.json')

$node = Join-Path $PSScriptRoot '../../online/rust/target/debug/rinkside-node.exe'
$relay = Join-Path $PSScriptRoot '../../online/zamboni/ZamboniDedicated/bin/Debug/net8.0/ZamboniDedicated.exe'
& dotnet $assembly $node $relay $build (Join-Path $PSScriptRoot '../../online/matchserver/matchserver.py')
$code = $LASTEXITCODE
Remove-Item -Recurse -Force $build
if ($code -ne 0) { throw "Orchestrator end-to-end run failed" }
