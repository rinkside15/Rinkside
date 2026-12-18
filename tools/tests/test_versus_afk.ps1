# Away-from-keyboard Versus search, end to end on this PC: a peer-hosted Blaze server (as prod),
# the stand-in match server (test_slot_matchserver.py) and stand-in players (test_versus_afk.cs).
# A player whose opponent leaves team select is not searched for again (ServerGame.NoteTeamSelectSplit).
# Uses 127.0.0.1 ports 16790 (core), 8091 (api), 3951, 28091. Build online/blazeserver/BlazeServer.csproj
# -c Debug first. -Out keeps the results: summary.txt (the checks) and blaze.log.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe",
      [string]$Bin = (Join-Path $PSScriptRoot '../../online/blazeserver/bin/Debug/net8.0'),
      [string]$Out = "",
      [int]$Core = 16790, [int]$MatchPort = 28091)
$ErrorActionPreference = "Stop"
if (!(Test-Path -LiteralPath $Compiler)) {
    $Compiler = @(Get-ChildItem "C:\Program Files*\Microsoft Visual Studio\*\*\MSBuild\Current\Bin\Roslyn\csc.exe" -ErrorAction SilentlyContinue)[0].FullName
}
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !$Compiler) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $Bin 'blazeserver.dll'))) { throw "Build online/blazeserver/BlazeServer.csproj first" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$root = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-versus-afk-" + [guid]::NewGuid().ToString('N'))
$build = Join-Path $root 'client'
New-Item -ItemType Directory -Path $build | Out-Null
Copy-Item (Join-Path $Bin '*.dll') $build
$framework = Get-ChildItem $runtimeRoot -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' }
$refs = @($framework | ForEach-Object { '/r:' + $_.FullName }) + @(Get-ChildItem $build -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
$clientDll = Join-Path $build 'versusafk.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe "/out:$clientDll" @refs (Join-Path $PSScriptRoot 'test_versus_afk.cs')
if ($LASTEXITCODE -ne 0) { Remove-Item -LiteralPath $root -Recurse -Force; throw "C# client compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'versusafk.runtimeconfig.json')

$procs = @()
$dir = Join-Path $root 'blaze'
try {
    New-Item -ItemType Directory -Path $dir | Out-Null
    @"
CoreServerIp: 127.0.0.1
CoreServerPort: $Core
ListenIp: 127.0.0.1
LogLevel: Info
DatabaseConnectionString: ''
HostRedirectorInstance: false
ApiServerPort: '8091'
CertPath: no-certificate.pfx
CoreServerZProtocolPort: 3951
ZamboniTopology: PeerHosted
MatchServerUrl: http://127.0.0.1:$MatchPort
MatchServerKey: test-key
Telemetry: false
ResultQueuePath: ''
"@ | Set-Content (Join-Path $dir 'zamboni-config.yml')
    '' | Set-Content (Join-Path $dir 'stdin.txt')
    $procs += Start-Process python -ArgumentList '-I', "`"$(Join-Path $PSScriptRoot 'test_slot_matchserver.py')`"", $MatchPort, "`"$(Join-Path $root 'match.jsonl')`"", 'nobody' `
        -PassThru -NoNewWindow
    $procs += Start-Process dotnet -ArgumentList "`"$(Join-Path $Bin 'blazeserver.dll')`"" -WorkingDirectory $dir -PassThru -NoNewWindow `
        -RedirectStandardInput (Join-Path $dir 'stdin.txt') -RedirectStandardOutput (Join-Path $dir 'out.log') -RedirectStandardError (Join-Path $dir 'err.log')
    # The core port listening (the log is written in bursts).
    $end = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $end -and !(Get-NetTCPConnection -State Listen -LocalPort $Core -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 250 }
    Start-Sleep -Seconds 2
    $result = & dotnet $clientDll 127.0.0.1 $Core 2>&1 | Out-String
    $failed = $LASTEXITCODE
    Write-Host $result
    if ($Out) {
        New-Item -ItemType Directory -Force $Out | Out-Null
        $result | Set-Content (Join-Path $Out 'summary.txt')
        Copy-Item (Join-Path $dir 'out.log') (Join-Path $Out 'blaze.log')
    }
    exit $failed
}
finally {
    foreach ($p in $procs) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 500
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
