# Blue/green slots end to end on this PC: slot a, slot b and a redirector-only Blaze side by side
# with a stand-in match server (test_slot_matchserver.py) and a stand-in game (test_slot_client.cs).
# Checks that their ports don't clash, the redirect follows the target file, slots send
# X-Blaze-Slot and their state in presence, outdated players and a draining slot refuse new games,
# and slot a exits 0 once its last game ends while slot b keeps answering. Uses the slot ports
# (16767/16768, 8082/8083, 3737/3738, 3939/3941, 42124, relays 17600-17700) on 127.0.0.1; no
# database or game. Build online/blazeserver/BlazeServer.csproj -c Debug first.
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe",
      [string]$Bin = (Join-Path $PSScriptRoot '../../online/blazeserver/bin/Debug/net8.0'),
      [int]$MatchPort = 28090)
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $Bin 'blazeserver.dll'))) { throw "Build online/blazeserver/BlazeServer.csproj first" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$root = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-slots-live-" + [guid]::NewGuid().ToString('N'))
$build = Join-Path $root 'client'
New-Item -ItemType Directory -Path $build | Out-Null
Copy-Item (Join-Path $Bin '*.dll') $build
$framework = Get-ChildItem $runtimeRoot -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' }
$refs = @($framework | ForEach-Object { '/r:' + $_.FullName }) + @(Get-ChildItem $build -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
$clientDll = Join-Path $build 'slotclient.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe "/out:$clientDll" @refs (Join-Path $PSScriptRoot 'test_slot_client.cs')
if ($LASTEXITCODE -ne 0) { Remove-Item -LiteralPath $root -Recurse -Force; throw "C# client compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'slotclient.runtimeconfig.json')

$failures = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "ok   $what" } else { $script:failures++; Write-Host "FAIL $what" }
}
function Until([string]$what, [int]$seconds, [scriptblock]$test) {
    $end = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $end) { if (& $test) { return $true }; Start-Sleep -Milliseconds 250 }
    Write-Host "timed out: $what"; return $false
}
function Client { & dotnet $clientDll @args 2>&1 | Out-String }

$procs = @{}
$matchLog = Join-Path $root 'match.jsonl'
$target = Join-Path $root 'active-slot'
$drainA = Join-Path $root 'a\drain'
$release = Join-Path $root 'release'
function Slot([string]$name, [hashtable]$c) {
    $dir = Join-Path $root $name
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    @"
CoreServerIp: 127.0.0.1
CoreServerPort: $($c.Core)
ListenIp: 127.0.0.1
LogLevel: Info
DatabaseConnectionString: ''
HostRedirectorInstance: $($c.Redirector)
ApiServerPort: '$($c.Api)'
CertPath: no-certificate.pfx
StartLocalGameServerProvider: true
CoreServerZProtocolPort: $($c.Callback)
ZamboniTopology: Dedicated
MatchServerUrl: http://127.0.0.1:$MatchPort
MatchServerKey: test-key
Telemetry: false
ResultQueuePath: ''
Slot: '$($c.Slot)'
DrainFile: '$($c.Drain)'
RedirectorOnly: $($c.Only)
RedirectTargetFile: '$($c.Target)'
GameServerProviders:
  this:
    Ip: auto
    PingSitePort: 17502
    ZProtocolPort: $($c.Provider)
"@ | Set-Content (Join-Path $dir 'zamboni-config.yml')
    @"
MatchmakingServers: ['127.0.0.1']
PublicIp: 127.0.0.1
ZProtocolPort: $($c.Provider)
PortRangeStart: $($c.From)
PortRangeEnd: $($c.To)
"@ | Set-Content (Join-Path $dir 'game-server-provider-config.yml')
    '' | Set-Content (Join-Path $dir 'stdin.txt')
    $p = Start-Process dotnet -ArgumentList "`"$(Join-Path $Bin 'blazeserver.dll')`"" -WorkingDirectory $dir -PassThru -NoNewWindow `
        -RedirectStandardInput (Join-Path $dir 'stdin.txt') -RedirectStandardOutput (Join-Path $dir 'out.log') -RedirectStandardError (Join-Path $dir 'err.log')
    $null = $p.Handle  # keeps the exit code readable
    $script:procs[$name] = $p
}
function Log([string]$name) { Get-Content (Join-Path $root "$name\out.log") -Raw -ErrorAction SilentlyContinue }

try {
    $fake = Start-Process python -ArgumentList '-I', "`"$(Join-Path $PSScriptRoot 'test_slot_matchserver.py')`"", $MatchPort, "`"$matchLog`"", 'user_3' `
        -PassThru -NoNewWindow
    $procs['match'] = $fake
    Slot 'a' @{ Slot = 'a'; Core = 16767; Api = 8082; Callback = 3939; Provider = 3737; From = 17600; To = 17650; Redirector = 'false'; Only = 'false'; Drain = $drainA; Target = '' }
    Slot 'b' @{ Slot = 'b'; Core = 16768; Api = 8083; Callback = 3941; Provider = 3738; From = 17650; To = 17700; Redirector = 'false'; Only = 'false'; Drain = (Join-Path $root 'b\drain'); Target = '' }
    Slot 'r' @{ Slot = ''; Core = 16999; Api = 8099; Callback = 3999; Provider = 3799; From = 17800; To = 17810; Redirector = 'true'; Only = 'true'; Drain = ''; Target = $target }
    foreach ($n in 'a', 'b', 'r') { Check (Until "$n started" 60 { (Log $n) -match 'Zamboni3 rolling started' }) "$n started" }

    # Ports: each slot's own, the redirector's only 42124.
    $listen = Get-NetTCPConnection -State Listen -LocalAddress 127.0.0.1, 0.0.0.0 -ErrorAction SilentlyContinue
    function Owner([int]$port) { ($listen | Where-Object LocalPort -eq $port | Select-Object -First 1).OwningProcess }
    Check ((Owner 16767) -eq $procs.a.Id -and (Owner 8082) -eq $procs.a.Id -and (Owner 3737) -eq $procs.a.Id -and (Owner 3939) -eq $procs.a.Id) "slot a listens on 16767, 8082, 3737, 3939"
    Check ((Owner 16768) -eq $procs.b.Id -and (Owner 8083) -eq $procs.b.Id -and (Owner 3738) -eq $procs.b.Id -and (Owner 3941) -eq $procs.b.Id) "slot b listens on 16768, 8083, 3738, 3941"
    Check ((Owner 42124) -eq $procs.r.Id -and !(Owner 16999) -and !(Owner 8099) -and !(Owner 3799) -and !(Owner 3999)) "the redirector listens on 42124 only"
    # NLog writes beside the program: one binary folder here, so the names must differ.
    Check ((Test-Path (Join-Path $Bin 'logs\server-a-*.log')) -and (Test-Path (Join-Path $Bin 'logs\server-b-*.log')) -and
           (Test-Path (Join-Path $Bin 'logs\server-redirector-*.log'))) "each slot and the redirector write their own log"

    # The redirect follows the target file, read on every redirect.
    Check ((Client redirect 127.0.0.1 42124) -match 'redirect ok 127\.0\.0\.1:16999') "no target file: the redirector's own CoreServerPort"
    '16767' | Set-Content $target
    Check ((Client redirect 127.0.0.1 42124) -match ':16767\b') "target file 16767: slot a"
    '16768' | Set-Content $target
    Check ((Client redirect 127.0.0.1 42124) -match ':16768\b') "target file switched to 16768: slot b, no restart"

    # A game on slot a, with its relay in slot a's port range; its player stays until released.
    $holder = Start-Process dotnet -ArgumentList "`"$clientDll`"", 'session', '127.0.0.1', '16767', 'user_1', '1001', 'create', "hold:`"$release`"" `
        -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $root 'holder.log')
    $procs['holder'] = $holder
    Check (Until "user_1's game" 30 { (Get-Content (Join-Path $root 'holder.log') -Raw -ErrorAction SilentlyContinue) -match 'create ok (\d+)' }) "slot a: a game is made"
    $gameId = [regex]::Match((Get-Content (Join-Path $root 'holder.log') -Raw), 'create ok (\d+)').Groups[1].Value
    Check (@(Get-NetUDPEndpoint -LocalPort 17600 -ErrorAction SilentlyContinue | Where-Object OwningProcess -eq $procs.a.Id).Count -gt 0) "its relay is slot a's, on 17600"

    # Presence: X-Blaze-Slot and the slot's state in the body; the outdated list comes back.
    Check (Until "presence from both slots" 30 { (Test-Path $matchLog) -and (Get-Content $matchLog -Raw) -match '"slot": "b"' -and (Get-Content $matchLog -Raw) -match '"slot": "a"' }) "presence from both slots"
    $presence = Get-Content $matchLog | ForEach-Object { $_ | ConvertFrom-Json } | Where-Object path -eq '/api/server/presence'
    Check (@($presence | Where-Object { $_.slot -eq 'a' -and $_.body.slot -eq 'a' -and $_.body.draining -eq $false }).Count -gt 0) "slot a: header a, body slot a, not draining"
    Check (@($presence | Where-Object { $_.slot -eq 'b' -and $_.body.slot -eq 'b' }).Count -gt 0) "slot b: header b, body slot b"

    # Outdated (user_3): refused on slot b; another player is not.
    $out = Client session 127.0.0.1 16768 user_3 1003 create search
    Check ($out -match 'create error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH' -and $out -match 'search error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH') "outdated user_3: create and search refused"
    $out = Client session 127.0.0.1 16768 user_2 1002 create
    Check ($out -match 'create ok') "user_2 on slot b: a game is made"

    # Drain slot a: new games refused, the running one kept, slot b unaffected.
    '' | Set-Content $drainA
    Check (Until "slot a draining" 10 { (Log 'a') -match 'drain: started' }) "slot a: drain started"
    $out = Client session 127.0.0.1 16767 user_4 1004 create search "join:$gameId"
    Check ($out -match 'create error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH' -and $out -match 'search error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH' -and
           $out -match 'join error GAMEMANAGER_ERR_GAME_PROTOCOL_VERSION_MISMATCH') "draining slot a refuses create, search and join"
    Check ((Log 'a') -match "drain: waiting for game $gameId") "slot a logs the game it waits for"
    Start-Sleep -Seconds 3
    Check (!$procs.a.HasExited) "slot a keeps running while its game is on"
    Check (Until "draining presence" 15 { (Get-Content $matchLog | ForEach-Object { $_ | ConvertFrom-Json } | Where-Object { $_.slot -eq 'a' -and $_.body.draining -eq $true }) -ne $null }) "slot a reports draining in presence"
    Check ((Client session 127.0.0.1 16768 user_5 1005 create) -match 'create ok') "slot b still makes games"

    # The last game ends: slot a exits 0.
    '' | Set-Content $release
    Check (Until "slot a exits" 30 { $procs.a.HasExited }) "slot a exits once its game is over"
    Check ($procs.a.ExitCode -eq 0) "slot a's exit code is 0"
    Check ((Log 'a') -match 'drain: exiting: nothing left in progress') "slot a logs why it exited"
    Check (!$procs.b.HasExited -and ((Client session 127.0.0.1 16768 user_6 1006 create) -match 'create ok')) "slot b keeps answering"
    Check ((Client redirect 127.0.0.1 42124) -match ':16768\b') "the redirector keeps answering with slot b"
}
finally {
    foreach ($p in $procs.Values) { if (!$p.HasExited) { taskkill /T /F /PID $p.Id 2>&1 | Out-Null } }
    Start-Sleep -Milliseconds 500
    if ($env:RINKSIDE_KEEP_SLOT_TEST) { Write-Host "kept $root" } else { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($failures) { throw "$failures slot process checks failed" }
Write-Host "all passed"
