# Regenerate the golden ZProtocol frames from the real ZProtocol.cs (the pinned repo
# beside this one), compiled against the installed .NET 8 runtime. No NuGet or SDK needed.
param(
    [string]$ZProtocol = (Join-Path $PSScriptRoot '..\..\..\..\..\..\..\ZProtocol'),
    [string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe")
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $ZProtocol 'ZProtocol.cs'))) { throw "ZProtocol.cs not found in $ZProtocol" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-golden-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$assemblies = @('System.Private.CoreLib', 'System.Runtime', 'System.Console', 'System.Text.Json',
    'System.Threading', 'System.Threading.Tasks', 'System.Collections', 'System.Memory',
    'System.Runtime.Extensions', 'System.Text.Encodings.Web', 'System.Linq')
$refs = $assemblies | ForEach-Object { '/r:' + (Join-Path $runtimeRoot ($_ + '.dll')) }
$globals = Join-Path $build 'GlobalUsings.cs'
'global using System; global using System.IO; global using System.Threading; global using System.Threading.Tasks;' | Set-Content $globals
$assembly = Join-Path $build 'gen.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs $globals `
    (Join-Path $ZProtocol 'ZProtocol.cs') (Join-Path $ZProtocol 'ZamboniTopology.cs') (Join-Path $PSScriptRoot 'gen_golden.cs')
if ($LASTEXITCODE -ne 0) { throw "Generator compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'gen.runtimeconfig.json')
& dotnet $assembly $PSScriptRoot
if ($LASTEXITCODE -ne 0) { throw "Generator failed" }
Remove-Item -Recurse -Force $build
