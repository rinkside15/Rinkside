# Blaze command handlers end to end over the real protocol: one Blaze server on a throwaway
# PostgreSQL database and a stand-in game (test_blaze_protocol_client.cs) that sends settings,
# matchmaking and HUT commands before sign-in, after sign-out, while disconnecting and signed in.
# A step must get an answer (a result or a Blaze error), never silence, and the server log must
# hold no handler exception. Prod logged both kinds: NullReferenceException in UserSettingsLoad/
# LoadAll/Save and the game manager for a connection with no player, ArgumentNullException in HUT
# viewCards for a request without a card list.
#
# Build online/blazeserver/BlazeServer.csproj -c Release first. Needs a PostgreSQL server (the
# portable one on 5433 by default); the rig creates and drops its own database. Uses 127.0.0.1
# ports 16867, 8182, 3747, 3949 and relays 17900-17950. Writes results.log, transcript.txt and the
# server log to -Out (default out/blaze-protocol-<time>).
param([string]$Compiler = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe",
      [string]$Bin = (Join-Path $PSScriptRoot '../../online/blazeserver/bin/Release/net8.0'),
      [string]$PgBin = (Join-Path $env:USERPROFILE 'Downloads\pgsql-portable\pgsql\bin'),
      [int]$PgPort = 5433,
      [string]$PgUser = 'postgres',
      [string]$Out = '')
$ErrorActionPreference = "Stop"
$dotnet = (Get-Command dotnet -ErrorAction SilentlyContinue).Source
if (!$dotnet -or !(& $dotnet --list-runtimes 2>$null)) { $dotnet = Join-Path $env:USERPROFILE '.dotnet\dotnet.exe' }
$runtime = (& $dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
if (!$runtime -or !(Test-Path -LiteralPath $Compiler)) { throw "Requires the .NET 8 runtime and Visual Studio C# compiler" }
if (!(Test-Path -LiteralPath (Join-Path $Bin 'blazeserver.dll'))) { throw "Build online/blazeserver/BlazeServer.csproj -c Release first" }
$null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
$runtimeRoot = Join-Path $Matches[2] $Matches[1]
if (!$Out) { $Out = Join-Path $PSScriptRoot ("..\..\out\blaze-protocol-" + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Path $Out -Force | Out-Null
$Out = (Resolve-Path $Out).Path
$root = Join-Path ([System.IO.Path]::GetTempPath()) ("rinkside-protocol-" + [guid]::NewGuid().ToString('N'))
$build = Join-Path $root 'client'
New-Item -ItemType Directory -Path $build | Out-Null
Copy-Item (Join-Path $Bin '*.dll') $build
$framework = Get-ChildItem $runtimeRoot -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' }
$refs = @($framework | ForEach-Object { '/r:' + $_.FullName }) + @(Get-ChildItem $build -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
$clientDll = Join-Path $build 'protocolclient.dll'
& $Compiler /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe "/out:$clientDll" @refs (Join-Path $PSScriptRoot 'test_blaze_protocol_client.cs')
if ($LASTEXITCODE -ne 0) { Remove-Item -LiteralPath $root -Recurse -Force; throw "C# client compilation failed" }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $build 'protocolclient.runtimeconfig.json')

$dbName = 'rinkside_protocol_rig'
$db = "Host=127.0.0.1;Port=$PgPort;Username=$PgUser;Database=$dbName"
& (Join-Path $PgBin 'dropdb.exe') -h 127.0.0.1 -p $PgPort -U $PgUser --if-exists $dbName
& (Join-Path $PgBin 'createdb.exe') -h 127.0.0.1 -p $PgPort -U $PgUser $dbName
if ($LASTEXITCODE -ne 0) { throw "createdb failed (is PostgreSQL running on $PgPort?)" }

$results = Join-Path $Out 'results.log'
$transcript = Join-Path $Out 'transcript.txt'
'' | Set-Content $results; '' | Set-Content $transcript
$failures = 0
function Note([string]$line) { Write-Host $line; Add-Content $results $line }
function Check([bool]$ok, [string]$what) {
    if ($ok) { Note "ok   $what" } else { $script:failures++; Note "FAIL $what" }
}
function Until([string]$what, [int]$seconds, [scriptblock]$test) {
    $end = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $end) { if (& $test) { return $true }; Start-Sleep -Milliseconds 250 }
    Note "timed out: $what"; return $false
}
# One stand-in game run: returns @{ step = answer line }.
function Client([string]$name, [string[]]$steps) {
    $text = & $dotnet $clientDll 127.0.0.1 16867 @steps 2>&1 | Out-String
    Add-Content $transcript "## $name`n$text"
    $answers = [ordered]@{}
    # A step sent again answers as "<step>#2", "#3"...
    foreach ($line in ($text -split "`r?`n")) {
        if ($line -notmatch '^(\S+) (ok|error|fail)\b ?(.*)$') { continue }
        $key = $Matches[1]; $n = 2
        while ($answers.Contains($key)) { $key = "$($Matches[1])#$n"; $n++ }
        $answers[$key] = "$($Matches[2]) $($Matches[3])".Trim()
    }
    return $answers
}
function Answered($a, [string]$step) { $a.Contains($step) -and $a[$step] -notmatch '^fail' -and $a[$step] -ne 'error ERR_SYSTEM' }
# Refused with a Blaze error; ERR_SYSTEM is what an exception in the handler turns into.
function Refused($a, [string]$step) { $a.Contains($step) -and $a[$step] -match '^error ' -and $a[$step] -ne 'error ERR_SYSTEM' }
function Psql([string]$sql) { (& (Join-Path $PgBin 'psql.exe') -h 127.0.0.1 -p $PgPort -U $PgUser -d $dbName -tAc $sql | Out-String).Trim() }

$dir = Join-Path $root 'server'
New-Item -ItemType Directory -Path $dir | Out-Null
@"
CoreServerIp: 127.0.0.1
CoreServerPort: 16867
ListenIp: 127.0.0.1
LogLevel: Info
DatabaseConnectionString: '$db'
HostRedirectorInstance: false
ApiServerPort: '8182'
CertPath: no-certificate.pfx
StartLocalGameServerProvider: true
CoreServerZProtocolPort: 3949
ZamboniTopology: Dedicated
MatchServerUrl: ''
Telemetry: false
ResultQueuePath: ''
Slot: 'rig'
GameServerProviders:
  this:
    Ip: auto
    PingSitePort: 17512
    ZProtocolPort: 3747
"@ | Set-Content (Join-Path $dir 'zamboni-config.yml')
@"
MatchmakingServers: ['127.0.0.1']
PublicIp: 127.0.0.1
ZProtocolPort: 3747
PortRangeStart: 17900
PortRangeEnd: 17950
"@ | Set-Content (Join-Path $dir 'game-server-provider-config.yml')
'' | Set-Content (Join-Path $dir 'stdin.txt')
$logsBefore = @(Get-ChildItem (Join-Path $Bin 'logs\server-rig-*.log') -ErrorAction SilentlyContinue | ForEach-Object { @{ Path = $_.FullName; Length = $_.Length } })
$server = Start-Process $dotnet -ArgumentList "`"$(Join-Path $Bin 'blazeserver.dll')`"" -WorkingDirectory $dir -PassThru -NoNewWindow `
    -RedirectStandardInput (Join-Path $dir 'stdin.txt') -RedirectStandardOutput (Join-Path $dir 'out.log') -RedirectStandardError (Join-Path $dir 'err.log')
$null = $server.Handle
function ServerLog { Get-Content (Join-Path $dir 'out.log') -Raw -ErrorAction SilentlyContinue }

try {
    Check (Until 'server started' 90 { (ServerLog) -match 'Zamboni3 rolling started' }) "server started"
    Check ((ServerLog) -match 'Hockey Ultimate Team on') "HUT is on (database reachable)"

    # Before sign-in: every command gets an answer, settings and games refuse.
    $a = Client 'not signed in' @('settings-load', 'settings-loadall', 'settings-save', 'create', 'search', 'join:1', 'deckinfo', 'viewcards-absent')
    foreach ($s in 'settings-load', 'settings-loadall', 'settings-save', 'create', 'search', 'join') { Check (Refused $a $s) "not signed in: $s refused ($($a[$s]))" }
    foreach ($s in 'deckinfo', 'viewcards-absent') { Check (Refused $a $s) "not signed in: $s refused ($($a[$s]))" }

    # Signed in: the normal answers, HUT viewCards for each kind of card list.
    # One card of rig_a's (account id 2001), every column set as HutHelper.ReadCardData reads it.
    $card = Psql ("INSERT INTO hut_cards (user_id, state_id, db_id, formation_id, free, career_remaining, injury_games, injury_type, " +
        "morale, owners, preferred_position_id, discard_price, rare_flag, rating, salary_cap, sub_type, date_issued, team_id, " +
        "uses_remaining) VALUES (2001, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 50, 0, 0, 0, 0, 0) RETURNING card_id")
    $card = ($card -split "`r?`n")[0]
    Check ($card -match '^[1-9]\d*$') "a HUT card in the database ($card)"
    $a = Client 'signed in' @('login:rig_a:2001', 'settings-save', 'settings-load', 'settings-loadall', 'deckinfo',
        'viewcards-absent', 'viewcards-empty', "viewcards-id:$card", 'viewcards-missing', 'create', 'logout', 'settings-load', 'viewcards-absent')
    Check ($a['login'] -match '^ok') "sign in ($($a['login']))"
    Check ($a['settings-save'] -match '^ok') "signed in: settings-save ($($a['settings-save']))"
    Check ($a['settings-loadall'] -match '^ok keys=[1-9]') "signed in: settings-loadall has the saved key ($($a['settings-loadall']))"
    Check ($a['deckinfo'] -match '^ok') "signed in: deckinfo ($($a['deckinfo']))"
    Check ($a['settings-load'] -eq 'ok data=saved') "signed in: settings-load reads the saved value ($($a['settings-load']))"
    Check ($a['viewcards-absent'] -eq 'ok cards=0 ids=') "viewCards without a card list: no cards ($($a['viewcards-absent']))"
    Check ($a['viewcards-empty'] -eq 'ok cards=0 ids=') "viewCards with an empty list: no cards ($($a['viewcards-empty']))"
    Check ($a['viewcards-id'] -eq "ok cards=1 ids=$card") "viewCards with a real card: that card ($($a['viewcards-id']))"
    Check (Answered $a 'viewcards-missing') "viewCards with a card that does not exist: answered ($($a['viewcards-missing']))"
    Check ($a['create'] -match '^ok') "signed in: create game ($($a['create']))"
    # Logout keeps the session until the connection closes (logout is a no-op on this server).
    Check (Answered $a 'settings-load#2') "after logout: settings-load answered ($($a['settings-load#2']))"
    Check (Answered $a 'viewcards-absent#2') "after logout: viewCards answered ($($a['viewcards-absent#2']))"

    # Dropping the connection with a command in flight, then signing in again as the same player.
    $null = Client 'drop during settings' @('login:rig_b:2002', 'race:settings-loadall')
    $null = Client 'drop during create' @('login:rig_c:2003', 'race:create')
    $null = Client 'drop during viewcards' @('login:rig_d:2004', 'race:viewcards-absent')
    Start-Sleep -Seconds 2
    $a = Client 'sign in again' @('login:rig_b:2002', 'settings-save', 'settings-load', 'create')
    Check ($a['login'] -match '^ok' -and $a['settings-load'] -eq 'ok data=saved') "same player signs in again after a drop ($($a['settings-load']))"
    Check ($a['create'] -match '^ok') "same player creates a game after a drop ($($a['create']))"

    Check (!$server.HasExited) "server still running"
} finally {
    if (!$server.HasExited) { Stop-Process -Id $server.Id -Force }
    Start-Sleep -Milliseconds 500
    $log = ServerLog
    Copy-Item (Join-Path $dir 'out.log') (Join-Path $Out 'server-out.log') -ErrorAction SilentlyContinue
    foreach ($f in Get-ChildItem (Join-Path $Bin 'logs\server-rig-*.log') -ErrorAction SilentlyContinue) {
        $before = ($logsBefore | Where-Object { $_.Path -eq $f.FullName } | Select-Object -First 1).Length
        $bytes = [System.IO.File]::ReadAllBytes($f.FullName)
        $from = if ($before) { [int]$before } else { 0 }
        $log += [System.Text.Encoding]::UTF8.GetString($bytes, $from, $bytes.Length - $from)
    }
    $log | Set-Content (Join-Path $Out 'server.log')
    $thrown = @([regex]::Matches($log, '(?m)^\s+at .*?(\w+Component\w*)\.(\w+Async)\(') | ForEach-Object { "$($_.Groups[1].Value).$($_.Groups[2].Value)" } | Sort-Object -Unique)
    $kinds = @([regex]::Matches($log, 'ProtoFireError occured\|(System\.\w+)') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    Check ($kinds.Count -eq 0) "server log: no handler exception ($($kinds -join ', ') in $($thrown -join ', '))"
    & (Join-Path $PgBin 'dropdb.exe') -h 127.0.0.1 -p $PgPort -U $PgUser --if-exists $dbName
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
Note "$failures failure(s); artifacts in $Out"
exit [int]($failures -ne 0)
