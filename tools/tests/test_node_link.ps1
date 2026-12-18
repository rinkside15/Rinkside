# Compile the isolated node link and void rule tests (Blaze's side of contract C) against the
# installed .NET 8 runtime. No NuGet packages, Blaze dependencies or network; loopback only.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-node-link-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Text.Json', 'System.Threading',
    'System.Threading.Tasks', 'System.Collections', 'System.Collections.Concurrent', 'System.Linq', 'System.Memory',
    'System.Net.Primitives', 'System.Net.Sockets', 'Microsoft.Win32.Primitives', 'System.Security.Cryptography', 'System.Runtime.Extensions', 'System.Text.Encoding.Extensions')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.IO; global using System.Linq; global using System.Collections.Generic; global using System.Threading; global using System.Threading.Tasks;' | Set-Content $globals
$assembly = Join-Path $build 'tests.dll'
$blaze = Join-Path $PSScriptRoot '../../online/blazeserver'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs $globals `
    (Join-Path $blaze 'NodeLinkAuth.cs') (Join-Path $blaze 'NodeLink.cs') (Join-Path $blaze 'ServerFailures.cs') (Join-Path $PSScriptRoot 'test_node_link.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
& dotnet $assembly (Join-Path $PSScriptRoot '../../online/rust/crates/node/tests/golden/link_v1.txt')
$code = $LASTEXITCODE
Remove-Item -Recurse -Force $build
if ($code -ne 0) { throw "Node link tests failed" }
