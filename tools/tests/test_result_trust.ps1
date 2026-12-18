# Compile the isolated game-report trust and result queue tests against the installed .NET 8 runtime.
# No NuGet packages, SDK, Blaze dependencies, credentials or network are needed.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-result-trust-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Net.Http',
    'System.Net.Http.Json', 'System.Text.Json', 'System.Threading', 'System.Threading.Tasks',
    'System.Collections', 'System.Collections.Concurrent', 'System.Linq', 'System.IO.FileSystem', 'System.Globalization', 'System.Memory', 'System.Net.Primitives',
    'System.Text.Encoding', 'System.Text.Encoding.Extensions', 'System.Runtime.Extensions', 'System.Private.Uri')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.IO; global using System.Linq; global using System.Collections.Generic; global using System.Net.Http; global using System.Threading.Tasks;' | Set-Content $globals
$assembly = Join-Path $build 'tests.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs $globals `
    (Join-Path $PSScriptRoot '../../online/blazeserver/ReportTrust.cs') (Join-Path $PSScriptRoot '../../online/blazeserver/ResultQueue.cs') (Join-Path $PSScriptRoot '../../online/blazeserver/ReportLines.cs') (Join-Path $PSScriptRoot 'test_result_trust.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
& dotnet $assembly
if ($LASTEXITCODE -ne 0) { throw "Result trust tests failed" }
