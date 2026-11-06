# One-command same-PC online test: a fresh match server, the Blaze server and two
# game copies (scripts\online_local.ps1) signed in as Player1 / Player2, with those
# accounts created on the match server so results, ranks and gamertag tags work.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\online_test.ps1
#   -Role1 / -Role2 <dev|donator>   give Player1 / Player2 a gamertag role
#   -Rating1 / -Rating2 <elo>       start them at this rating, already placed
#   -Count <2..4>                   game copies (Player1..PlayerN), default 2
#   -Database <conn>                the Blaze server's PostgreSQL (EASHL clubs, HUT), e.g.
#                                   "Host=127.0.0.1;Port=5433;Username=postgres;Database=rinkside"
#   -Server <ipv4>                  the address the games reach the Blaze server at (a test proxy)
#   -Tunnel                         peer traffic, friends and invites through the match
#                                   server's game tunnel, as online (UDP 47801)
#   -Otp                            also run the dedicated game servers (Online Team Play,
#                                   EASHL drop-in: tools/zamboni) on this PC
#   -VersusRelay                    with -Otp: Versus and HUT on the dedicated game server too
#                                   (VersusOnGameServer; give every copy NHL_VERSUS_REPEAT=1)
#   -GameRoot <dir>                 game files (default: the dev build's game\)
#   -Exe <path>                     the game program, relative to the repo (default: the dev build)
#   -Updates <dir> -Release <ver>   online only on the newest release: the match server reads
#                                   <dir>\manifest.json (and linux\manifest.json) as on the
#                                   server, and the tickets (-Tunnel) say they are <ver>
#   -GmcTemplate <file>             GM Connected's league template (tools/gmc_template.py;
#                                   default out\gmc-template.json.gz when it is there)
#   -Keep                           keep the previous run's match server database
#   -Stop                           stop the servers and games of a previous run
#   $env:RINKSIDE_OBSERVER_ALIAS=1  Blaze gives observers index 12 (ObserverAliasSlot), so a
#                                   full lobby (Versus, HUT, 12 players) can be watched
#
# Needs: Python 3 (py), the dev build, and the Blaze server built with the .NET 8
# SDK (tools\blazeserver\README.md). Everything runs under out\online-test.
param(
    [string]$Role1 = "",
    [string]$Role2 = "",
    [int]$Rating1 = 0,
    [int]$Rating2 = 0,
    [string]$GameRoot = "",
    [ValidateRange(2, 4)][int]$Count = 2,
    [switch]$Otp,
    [switch]$VersusRelay,
    [switch]$Tunnel,
    [string]$Database = "",
    [string]$Server = "",
    [string]$Exe = "",
    [string]$Updates = "",
    [string]$Release = "",
    [string]$GmcTemplate = "",
    [switch]$Keep,
    [switch]$Stop
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$run = Join-Path $repo "out\online-test"
$pids = Join-Path $run "pids.txt"

if (Test-Path $pids) {
    foreach ($id in Get-Content $pids) { Stop-Process -Id $id -ErrorAction SilentlyContinue }
    Remove-Item $pids
}
Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$repo*" } |
    Stop-Process -ErrorAction SilentlyContinue
if ($Stop) { Write-Host "[online-test] stopped"; return }

if (-not $GameRoot) { $GameRoot = Join-Path $repo "out\build\win-amd64-vk-ffx\game" }
$blaze = Join-Path $repo "tools\blazeserver\bin\Debug\net8.0\blazeserver.exe"
if (-not (Test-Path $blaze)) { throw "Blaze server not built: dotnet build tools\blazeserver" }
New-Item -ItemType Directory -Force $run, (Join-Path $run "blaze") | Out-Null
$db = Join-Path $run "matchserver.db"
if (-not $Keep) { Remove-Item "$db*" -ErrorAction SilentlyContinue }
$key = "online-test-key"
$started = @()

# 1. Match server (accounts, ranks, tags, results).
$matchArgs = @("`"$(Join-Path $repo 'tools\matchserver\matchserver.py')`"", "--db", "`"$db`"",
    "--host", "127.0.0.1", "--server-key", $key)
if ($Updates) { $matchArgs += @("--updates", "`"$Updates`"") }
# GM Connected: the game asks for its league service on port 80 of the server (Caddy's online).
if (-not $GmcTemplate) { $GmcTemplate = Join-Path $repo "out\gmc-template.json.gz" }
if (Test-Path $GmcTemplate) {
    $matchArgs += @("--gmc-template", "`"$GmcTemplate`"", "--league-port", "80")
} else {
    Write-Host "[online-test] no GM Connected template ($GmcTemplate): GM Connected is off"
}
$match = Start-Process -FilePath "py" -PassThru -WindowStyle Minimized -ArgumentList $matchArgs `
    -RedirectStandardError (Join-Path $run "matchserver.log")
$started += $match.Id
$api = "http://127.0.0.1:8470"
for ($i = 0; $i -lt 50; $i++) {
    try { Invoke-RestMethod "$api/api/modes" | Out-Null; break } catch { Start-Sleep -Milliseconds 200 }
}
$names = 1..$Count | ForEach-Object { "Player$_" }
foreach ($name in $names) {
    try {
        Invoke-RestMethod "$api/api/register" -Method Post -ContentType "application/json" `
            -Body (@{ username = $name; password = "online-test" } | ConvertTo-Json) | Out-Null
    } catch { if (-not $Keep) { throw } }  # kept database: the account exists
}
# Their sessions, as the launcher passes them (F1 menu, global chat).
$tokens = foreach ($name in $names) {
    (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" `
        -Body (@{ username = $name; password = "online-test" } | ConvertTo-Json)).token
}
# Roles and starting ratings go straight into the test database (a placed player
# has PLACEMENT_GAMES ranked games).
$seed = @"
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
for name, role, rating in (("Player1", sys.argv[2], int(sys.argv[3])), ("Player2", sys.argv[4], int(sys.argv[5]))):
    uid = db.execute("SELECT id FROM users WHERE username = ?", (name,)).fetchone()[0]
    db.execute("UPDATE users SET role = ? WHERE id = ?", ("" if role == "-" else role, uid))
    if rating:
        db.execute("INSERT OR IGNORE INTO stats (user_id, rating) VALUES (?, ?)", (uid, rating))
        db.execute("UPDATE stats SET rating = ?, ranked_games = MAX(ranked_games, 5) WHERE user_id = ?", (rating, uid))
db.commit()
"@
$seedFile = Join-Path $run "seed.py"
$seed | Set-Content -Encoding ascii $seedFile  # (a multi-line -c argument doesn't survive PowerShell 5)
# "-" for no role: PowerShell 5 drops empty arguments to native commands.
py $seedFile $db ($(if ($Role1) { $Role1 } else { "-" })) $Rating1 ($(if ($Role2) { $Role2 } else { "-" })) $Rating2
if ($LASTEXITCODE -ne 0) { throw "seeding the match server database failed" }

# 2. Blaze server, reporting to that match server. A per-user .NET install
# (dotnet-install.ps1 -InstallDir ~\.dotnet) is found through DOTNET_ROOT.
$userDotnet = Join-Path $env:USERPROFILE ".dotnet"
if (-not $env:DOTNET_ROOT -and (Test-Path (Join-Path $userDotnet "dotnet.exe"))) { $env:DOTNET_ROOT = $userDotnet }
@"
CoreServerIp: 127.0.0.1
ZamboniTopology: PeerHosted
MatchServerUrl: $api
MatchServerKey: $key
"@ + $(if ($Database) { "`nDatabaseConnectionString: $Database`n" } else { "" }) + $(if ($Server) { "`nListenIp: 127.0.0.1`n" } else { "" }) + $(if ($Otp) { @"

StartLocalGameServerProvider: true
GameServerProviders:
  this:
    Ip: auto
    PingSitePort: 17502
    ZProtocolPort: 3737
"@ } else { "" }) + $(if ($VersusRelay) { "`nVersusOnGameServer: true`n" } else { "" }) + $(if ($env:RINKSIDE_OBSERVER_ALIAS -eq "1") { "`nObserverAliasSlot: true`n" } else { "" }) | Set-Content -Encoding ascii (Join-Path $run "blaze\zamboni-config.yml")
$blazeProc = Start-Process -FilePath $blaze -WorkingDirectory (Join-Path $run "blaze") -PassThru -WindowStyle Minimized `
    -RedirectStandardOutput (Join-Path $run "blaze\blaze.log") -RedirectStandardError (Join-Path $run "blaze\blaze.err.log")
$started += $blazeProc.Id
Start-Sleep -Seconds 3
$started | Set-Content $pids

# 3. Two games; they look gamertag tags up on the same match server.
$env:NHL_MATCH_SERVER = $api
# Through the tunnel, each copy proves its account with a game ticket, as the launcher
# does (friends and invites need it).
$exeArgs = if ($Exe) { @{ Exe = $Exe } } else { @{} }
if ($Server) { $exeArgs.Server = $Server }
$tunnelArgs = if ($Tunnel) {
    $tickets = foreach ($token in $tokens) {
        $body = if ($Release) { @{ version = $Release; platform = "windows" } | ConvertTo-Json } else { "{}" }
        (Invoke-RestMethod "$api/api/game-ticket" -Method Post -Headers @{ Authorization = "Bearer $token" } `
            -ContentType "application/json" -Body $body).ticket
    }
    @{ Tunnel = "127.0.0.1:47801"; Tickets = ($tickets -join ",") }
} else { @{} }
& (Join-Path $PSScriptRoot "online_local.ps1") -GameRoot $GameRoot -Count $Count -DevPad -Accounts ($tokens -join ",") @tunnelArgs @exeArgs
$started += (Get-Process nhllegacy -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$repo*" }).Id
$started | Set-Content $pids
foreach ($name in $names) {
    $p = Invoke-RestMethod "$api/api/players/$name"
    Write-Host ("[online-test] {0}: {1}, rating {2}, role '{3}', tag {4:X6}" -f $name, $p.rank, $p.rating, $p.role, $p.tag.color)
}
Write-Host "[online-test] match server $api (log $run\matchserver.log), Blaze server log in $run\blaze"
Write-Host "[online-test] scripted controllers: out\online-local\p<N>\pad.txt (src/dev_pad.cpp)"
Write-Host "[online-test] stop everything: scripts\online_test.ps1 -Stop"
