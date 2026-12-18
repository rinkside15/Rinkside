# Pins what Blaze tells clients when the relay provider has no free port. Compiles the test
# against the built Blaze server (dotnet build online/blazeserver/BlazeServer.csproj -c Debug
# first) and runs it with a stand-in provider on loopback. Blaze's startup code fetches the
# public address from checkip.amazonaws.com, so this needs internet access.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe",
      [string]$Bin = (Join-Path $PSScriptRoot '../../online/blazeserver/bin/Debug/net8.0'))
$ErrorActionPreference = "Stop"
try { Invoke-WebRequest -UseBasicParsing -TimeoutSec 5 https://checkip.amazonaws.com/ | Out-Null }
catch { Write-Host "SKIPPED: checkip.amazonaws.com is unreachable and Blaze's startup needs it"; return }
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $Bin 'blazeserver.dll'))) { throw "Build online/blazeserver/BlazeServer.csproj first" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$build = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-no-port-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
Copy-Item (Join-Path $Bin '*.dll') $build
$framework = Get-ChildItem $runtimeRoot -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' }
$refs = @($framework | ForEach-Object { '/r:' + $_.FullName }) + @(Get-ChildItem $build -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
$assembly = Join-Path $build 'tests.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:enable /target:exe "/out:$assembly" @refs (Join-Path $PSScriptRoot 'test_no_port_topology.cs')
if ($LASTEXITCODE -ne 0) { throw "C# test compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'tests.runtimeconfig.json')
& dotnet $assembly
if ($LASTEXITCODE -ne 0) { throw "No-port topology test failed" }
