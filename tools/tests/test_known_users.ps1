# GM Connected names its league members by blaze id (lookupUsers BLAZE_ID); a member who is
# offline is answered from KnownUsers (online/blazeserver/KnownUsers.cs). End to end on this PC:
# a real Blaze server on a throwaway Postgres cluster and the stand-in game (test_slot_client.cs).
#   1. member signs in and leaves; another player looks the member up -> found
#   2. Blaze restarts (a deploy / slot switch); the lookup again -> found, from known_users
#   3. an id that never signed in -> none; a rename -> the new name after a restart
#   4. a match server account that never signed in to Blaze (the real online/matchserver) -> found
#      by its XUID, and still found after a restart with the match server down (stored)
#   5. control without a database: after a restart the member is not found (the reported bug)
# -PgBin: a PostgreSQL bin folder (initdb, pg_ctl, createdb); without it only the no-database checks
# run (the bug's repro). Build BlazeServer.csproj -c Debug first.
# Writes out/test-known-users/results.log (one ok/FAIL line per check, then the Blaze logs).
param([string]$PgBin = '',
      [string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe",
      [string]$Bin = (Join-Path $PSScriptRoot '../../online/blazeserver/bin/Debug/net8.0'),
      [int]$PgPort = 55432, [int]$MatchPort = 28091, [int]$RealMatchPort = 28092)
$ErrorActionPreference = "Stop"
$runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $Bin 'blazeserver.dll'))) { throw "Build online/blazeserver/BlazeServer.csproj first" }
if ($PgBin) { foreach ($exe in 'initdb', 'pg_ctl', 'createdb') { if (!(Test-Path (Join-Path $PgBin "$exe.exe"))) { throw "$exe.exe not in $PgBin" } } }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
$root = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-known-users-" + [guid]::NewGuid().ToString('N'))
$build = Join-Path $root 'client'
New-Item -ItemType Directory -Path $build | Out-Null
Copy-Item (Join-Path $Bin '*.dll') $build
$framework = Get-ChildItem $runtimeRoot -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' }
$refs = @($framework | ForEach-Object { '/r:' + $_.FullName }) + @(Get-ChildItem $build -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
$clientDll = Join-Path $build 'slotclient.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe "/out:$clientDll" @refs (Join-Path $PSScriptRoot 'test_slot_client.cs')
if ($LASTEXITCODE -ne 0) { Remove-Item -LiteralPath $root -Recurse -Force; throw "C# client compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'slotclient.runtimeconfig.json')

$out = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'out/test-known-users'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$results = Join-Path $out 'results.log'
"test_known_users $(Get-Date -Format s)" | Set-Content $results
$failures = 0
function Check([bool]$ok, [string]$what) {
    $line = if ($ok) { "ok   $what" } else { $script:failures++; "FAIL $what" }
    Write-Host $line; Add-Content $results $line
}
function Until([string]$what, [int]$seconds, [scriptblock]$test) {
    $end = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $end) { if (& $test) { return $true }; Start-Sleep -Milliseconds 250 }
    Write-Host "timed out: $what"; return $false
}
function Client { $ErrorActionPreference = 'Continue'; & dotnet $clientDll @args 2>&1 | Out-String }

$member = [uint64]'0x0009000000AB0001'   # a league member's XUID (= blaze id)
$other = [uint64]'0x0009000000AB0002'
$never = [uint64]'0x0009000000AB0003'
$blaze = $null
$realMs = $null
$run = 0
function Start-Blaze([string]$db, [int]$ms = $MatchPort) {
    $script:run++
    $dir = Join-Path $root "blaze$($script:run)"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    @"
CoreServerIp: 127.0.0.1
CoreServerPort: 16767
ListenIp: 127.0.0.1
LogLevel: Info
DatabaseConnectionString: '$db'
HostRedirectorInstance: false
ApiServerPort: '8082'
CertPath: no-certificate.pfx
StartLocalGameServerProvider: true
CoreServerZProtocolPort: 3939
ZamboniTopology: Dedicated
MatchServerUrl: http://127.0.0.1:$ms
MatchServerKey: test-key
Telemetry: false
ResultQueuePath: ''
Slot: 'a'
GameServerProviders:
  this:
    Ip: auto
    PingSitePort: 17502
    ZProtocolPort: 3737
"@ | Set-Content (Join-Path $dir 'zamboni-config.yml')
    @"
MatchmakingServers: ['127.0.0.1']
PublicIp: 127.0.0.1
ZProtocolPort: 3737
PortRangeStart: 17600
PortRangeEnd: 17650
"@ | Set-Content (Join-Path $dir 'game-server-provider-config.yml')
    '' | Set-Content (Join-Path $dir 'stdin.txt')
    $p = Start-Process dotnet -ArgumentList "`"$(Join-Path $Bin 'blazeserver.dll')`"" -WorkingDirectory $dir -PassThru -NoNewWindow `
        -RedirectStandardInput (Join-Path $dir 'stdin.txt') -RedirectStandardOutput (Join-Path $dir 'out.log') -RedirectStandardError (Join-Path $dir 'err.log')
    $null = $p.Handle
    $script:blaze = $p
    $ok = Until "blaze started" 60 { (Get-Content (Join-Path $dir 'out.log') -Raw -ErrorAction SilentlyContinue) -match 'Zamboni3 rolling started' }
    Check $ok "Blaze run $($script:run) started (database: $(if ($db) { 'yes' } else { 'none' }))"
}
function Stop-Blaze {
    if ($script:blaze -and !$script:blaze.HasExited) { taskkill /T /F /PID $script:blaze.Id 2>&1 | Out-Null }
    Start-Sleep -Milliseconds 800
}

$pgData = Join-Path $root 'pgdata'
$pgUp = $false
try {
    $fake = Start-Process py -ArgumentList '-3', '-I', "`"$(Join-Path $PSScriptRoot 'test_slot_matchserver.py')`"", $MatchPort, "`"$(Join-Path $root 'match.jsonl')`"", 'none' `
        -PassThru -NoNewWindow
    if ($PgBin) {
    & (Join-Path $PgBin 'initdb.exe') -D $pgData -U nhl -A trust -E UTF8 2>&1 | Out-Null
    # Not through a pipe: the server pg_ctl starts inherits it, and the pipe would never close.
    $ctl = Start-Process (Join-Path $PgBin 'pg_ctl.exe') -ArgumentList '-D', "`"$pgData`"", '-o', "`"-p $PgPort -h 127.0.0.1`"", '-l', "`"$(Join-Path $root 'pg.log')`"", '-w', 'start' `
        -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $root 'pg_ctl.out') -RedirectStandardError (Join-Path $root 'pg_ctl.err')
    $ctl.WaitForExit()
    $pgUp = $true
    & (Join-Path $PgBin 'createdb.exe') -h 127.0.0.1 -p $PgPort -U nhl nhl 2>&1 | Out-Null
    $db = "Host=127.0.0.1;Port=$PgPort;Username=nhl;Database=nhl"

    Start-Blaze $db
    Check ((Client session 127.0.0.1 16767 MemberA $member) -match 'login ok MemberA') "the member signs in, then leaves"
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$member") -match 'lookup ok MemberA') "same run: the offline member is found by id"
    Stop-Blaze

    Start-Blaze $db
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$member") -match 'lookup ok MemberA') "after a restart: the offline member is still found (known_users)"
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$never") -match 'lookup none') "an id that never signed in: none"
    Check ((Client session 127.0.0.1 16767 MemberA2 $member) -match 'login ok') "the member signs in again under a new name"
    Stop-Blaze
    Start-Blaze $db
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$member") -match 'lookup ok MemberA2') "after another restart: the new name"
    Stop-Blaze

    # A league member who has an account but has never signed in to this Blaze: asked of the match server.
    # Not -I: matchserver.py imports its sibling modules (spectate, gmconnected, ...).
    $real = Start-Process py -ArgumentList '-3', "`"$(Join-Path $PSScriptRoot '../../online/matchserver/matchserver.py')`"", '--db', "`"$(Join-Path $root 'ms.db')`"",
        '--host', '127.0.0.1', '--http-port', $RealMatchPort, '--tunnel-port', '47911', '--control', '127.0.0.1:47912',
        '--tunnel-url', 'http://127.0.0.1:47912', '--server-key', 'test-key', '--no-discord-bot' `
        -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $root 'ms.out') -RedirectStandardError (Join-Path $root 'ms.err')
    $script:realMs = $real
    $msUp = Until "match server up" 30 { try { (New-Object Net.Sockets.TcpClient('127.0.0.1', $RealMatchPort)).Close(); $true } catch { $false } }
    Check $msUp "the real match server started"
    $reg = try { Invoke-RestMethod -Method Post -Uri "http://127.0.0.1:$RealMatchPort/api/register" -ContentType 'application/json' `
        -Body '{"username":"LeagueGm","password":"test-pass-1234"}' } catch { $null }
    Check ($reg.username -eq 'LeagueGm') "an account LeagueGm is registered (it never signs in to Blaze)"
    $gm = [uint64](& py -3 -I -c "h=2166136261`nfor c in b'leaguegm': h=((h^c)*16777619)&0xFFFFFFFF`nprint(0x0009000000000000|h)")
    $denied = try { Invoke-RestMethod -Uri "http://127.0.0.1:$RealMatchPort/api/server/name?xuid=$gm"; $true } catch { $false }
    Check (!$denied) "/api/server/name refuses a request without the server key"
    Start-Blaze $db $RealMatchPort
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$gm") -match 'lookup ok LeagueGm') "LeagueGm, never signed in: found through the match server"
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$never") -match 'lookup none') "an XUID with no account: none"
    Stop-Blaze
    if (!$real.HasExited) { taskkill /T /F /PID $real.Id 2>&1 | Out-Null }
    Start-Blaze $db $RealMatchPort
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$gm") -match 'lookup ok LeagueGm') "after a restart with the match server down: LeagueGm from known_users"
    Stop-Blaze
    } else { Add-Content $results "no -PgBin: database checks skipped" }

    Start-Blaze ''
    Check ((Client session 127.0.0.1 16767 MemberA $member) -match 'login ok MemberA') "control: the member signs in, then leaves"
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$member") -match 'lookup ok MemberA') "control, same run: found from memory"
    Stop-Blaze
    Start-Blaze ''
    Check ((Client session 127.0.0.1 16767 Other $other "lookup:$member") -match 'lookup none') "control, no database: a restart forgets the member (the reported error)"
    Stop-Blaze
}
finally {
    Stop-Blaze
    if ($fake -and !$fake.HasExited) { taskkill /T /F /PID $fake.Id 2>&1 | Out-Null }
    if ($script:realMs -and !$script:realMs.HasExited) { taskkill /T /F /PID $script:realMs.Id 2>&1 | Out-Null }
    if ($pgUp) { & (Join-Path $PgBin 'pg_ctl.exe') -D $pgData -m immediate stop 2>&1 | Out-Null }
    foreach ($d in Get-ChildItem $root -Directory -Filter 'blaze*' -ErrorAction SilentlyContinue) {
        Add-Content $results "----- $($d.Name) out.log"
        Get-Content (Join-Path $d.FullName 'out.log') -ErrorAction SilentlyContinue | Select-String 'known_users|account name|logged in|rolling started|Database' | ForEach-Object { Add-Content $results $_.Line }
    }
    if ($env:RINKSIDE_KEEP_TEST) { Write-Host "kept $root" } else { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
}
Add-Content $results $(if ($failures) { "$failures checks failed" } else { "all passed" })
if ($failures) { throw "$failures known-user checks failed (see $results)" }
Write-Host "all passed ($results)"
