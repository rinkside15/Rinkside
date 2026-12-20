# The website's live rink (documentation/online/spectating-design.md): for each live relay game, mint an observer
# and start a copy of the game that watches it with the rink feed on
# (online/client/spectating/rink_feed.cpp posts its 3D motion samples to the match server).
# Operator only: players never see or start these copies (they watch inside their own game).
# It uses the Blaze server's internal mint (POST <blaze api>/observers) and NHL_OBSERVER=1,
# the internal observer mode the test rig also uses.
#
# Usage (on a PC with the game installed and a GPU: each copy renders):
#   powershell -File tools\e2e\rink_observer.ps1 -Game "C:\Games\NHL Legacy\nhllegacy.exe" `
#     -MatchServer https://example.org -BlazeApi http://127.0.0.1:8082/nhl14 -BlazeHost 192.0.2.1
# Keys come from the environment, never the command line: RINKSIDE_OBSERVER_KEY (the Blaze
# server's ObserverKey) and RINKSIDE_RINK_KEY (the match server's rink key).
# The observer key goes to -BlazeApi, so it must be https or this PC: the server's Blaze API
# answers on loopback only (tools/deploy/setup.sh), reach it through an SSH tunnel:
#   ssh -N -L 8082:127.0.0.1:8082 <user>@<server>
#
# Every copy of the game binds the game's fixed ports, so one PC runs one copy per address:
# -BindIps "192.0.2.10,192.0.2.11" runs one per listed address (NHL_ONLINE_IP); without it,
# one copy at a time.
param(
    [Parameter(Mandatory)] [string]$Game,
    [Parameter(Mandatory)] [string]$MatchServer,
    [Parameter(Mandatory)] [string]$BlazeApi,
    [Parameter(Mandatory)] [string]$BlazeHost,
    [string]$BindIps = "",
    [string]$WorkDir = "$env:LOCALAPPDATA\RinkSide\rink-observer",
    [int]$PollSeconds = 15,
    [int]$GoneSeconds = 120,   # a copy whose game left the lobby list this long is stopped
    [double]$Hours = 12,       # the script stops itself (and its copies) after this long
    [double]$Scale = 1,        # NHL_RINK_FEED_SCALE: game units to metres (rink_feed.cpp)
    [ValidateSet("off","h264_nvenc","h264_qsv","h264_amf")] [string]$VideoEncoder = "off"
)
$ErrorActionPreference = "Stop"
$videoEnabled = $VideoEncoder -ne "off"
if ($videoEnabled) { . "$PSScriptRoot/rink_video.ps1" }
$observerKey = $env:RINKSIDE_OBSERVER_KEY
$rinkKey = $env:RINKSIDE_RINK_KEY
if (-not $observerKey -or -not $rinkKey) { throw "set RINKSIDE_OBSERVER_KEY and RINKSIDE_RINK_KEY first" }
if (-not (Test-Path $Game)) { throw "no game at $Game" }
$MatchServer = $MatchServer.TrimEnd("/")
$BlazeApi = $BlazeApi.TrimEnd("/")
if ($BlazeApi -notmatch '^(https://|http://(127\.\d+\.\d+\.\d+|localhost|\[::1\])(:|/|$))') {
    throw "-BlazeApi must be https:// or this PC (an SSH tunnel): the observer key would cross the network in clear text"
}
$ips = @($BindIps -split "," | Where-Object { $_ } | ForEach-Object { $_.Trim() })
$slots = if ($ips.Count) { $ips } else { @("") }
New-Item -ItemType Directory -Force $WorkDir | Out-Null

$copies = @{}    # game id -> @{ Process; Ip; Name; Missing (time it left the list, or $null) }
$skip = @{}      # game id -> time until which it isn't asked again (refused or not on a relay)
$deadline = (Get-Date).AddHours($Hours)

function Mint([string]$player) {
    $body = @{ player = $player } | ConvertTo-Json -Compress
    try {
        return Invoke-RestMethod -Method Post -Uri "$BlazeApi/observers" -Body $body -ContentType "application/json" `
            -Headers @{ "X-Observer-Key" = $observerKey } -TimeoutSec 10
    } catch {
        $status = $_.Exception.Response.StatusCode.value__
        Write-Host "  mint for $player answered $status"
        return $null
    }
}

function Start-Copy($mint, [string]$ip) {
    $dir = Join-Path $WorkDir "game-$($mint.gameId)"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $env_ = @{
        NHL_ONLINE = "1"; NHL_ONLINE_SERVER = $BlazeHost; NHL_PROFILE_NAME = $mint.name
        NHL_OBSERVER = "1"; NHL_OBSERVER_TOKEN = $mint.token; NHL_OBSERVER_STREAM = $mint.relay
        NHL_OBSERVER_MODE = $mint.mode
        NHL_RINK_FEED = $MatchServer; NHL_RINK_FEED_KEY = $rinkKey; NHL_RINK_FEED_SCALE = "$Scale"
    }
    if ($ip) { $env_.NHL_ONLINE_IP = $ip }
    $psi = New-Object System.Diagnostics.ProcessStartInfo $Game
    $psi.Arguments = "--user_data_root `"$dir`""
    $psi.WorkingDirectory = Split-Path $Game
    $psi.UseShellExecute = $false
    foreach ($k in $env_.Keys) { $psi.EnvironmentVariables[$k] = $env_[$k] }
    return [System.Diagnostics.Process]::Start($psi)
}

function Stop-Copy([string]$id) {
    $c = $copies[$id]
    if ($videoEnabled) { Disable-GameVideo $c $id }
    if ($c.Process -and -not $c.Process.HasExited) {
        Stop-Process -Id $c.Process.Id -Force -ErrorAction SilentlyContinue
        $c.Process.WaitForExit(10000) | Out-Null
    }
    $copies.Remove($id)
    # Its user data (Start-Copy): game ids are new every match, so the folders would only pile up.
    Remove-Item -Recurse -Force (Join-Path $WorkDir "game-$id") -ErrorAction SilentlyContinue
}

try {
    while ((Get-Date) -lt $deadline) {
        $now = Get-Date
        try {
            $games = @((Invoke-RestMethod -Uri "$MatchServer/api/lobbies" -TimeoutSec 10).games |
                Where-Object { $_.playing -and $_.id -match '^\d+$' })
        } catch {
            Write-Host "[$($now.ToString('HH:mm:ss'))] match server unreachable: $($_.Exception.Message)"
            $games = @()
        }
        $live = @{}
        foreach ($g in $games) { $live[[string]$g.id] = $g }

        # Copies whose game ended (or that exited) go.
        foreach ($id in @($copies.Keys)) {
            $c = $copies[$id]
            # Not started again at once (a copy that crashes at boot would be minted and relaunched every
            # poll); its folder stays, with the log of the exit (a retry reuses it).
            if ($c.Process.HasExited) {
                if ($videoEnabled) { Disable-GameVideo $c $id }
                Write-Host "  game $id`: copy exited ($($c.Process.ExitCode)), retried in 5 min"
                $skip[$id] = $now.AddMinutes(5); $copies.Remove($id); continue
            }
            if ($live.ContainsKey($id)) { $c.Missing = $null; continue }
            if (-not $c.Missing) { $c.Missing = $now }
            elseif (($now - $c.Missing).TotalSeconds -ge $GoneSeconds) { Write-Host "  game $id`: over, stopping its copy"; Stop-Copy $id }
        }

        # New games, while an address is free.
        foreach ($id in $live.Keys) {
            if ($copies.ContainsKey($id) -or ($skip.ContainsKey($id) -and $skip[$id] -gt $now)) { continue }
            $busy = @($copies.Values | ForEach-Object { $_.Ip })
            $free = @($slots | Where-Object { $busy -notcontains $_ })
            if (-not $free.Count) { break }
            $player = @($live[$id].players)[0].username
            $mint = Mint $player
            if (-not $mint -or [string]$mint.gameId -ne $id) { $skip[$id] = $now.AddMinutes(5); continue }
            $p = Start-Copy $mint $free[0]
            $copies[$id] = @{ Process = $p; Ip = $free[0]; Name = $mint.name; Missing = $null
                CanStream = ($null -ne $mint.delay -and $mint.delay -eq 0) }
            Write-Host "  game $id ($($mint.mode)): $($mint.name) started (pid $($p.Id))"
        }

        Write-Host "[$($now.ToString('HH:mm:ss'))] $($live.Count) live games, $($copies.Count)/$($slots.Count) copies running"
        if (!$videoEnabled) { Start-Sleep -Seconds $PollSeconds; continue }
        foreach ($id in $copies.Keys) {
            $c = $copies[$id]
            if ($c.CanStream -and $live[$id].rink -and $live[$id].watchable) {
                try { Register-GameVideo $c $id } catch { Write-Warning "Video registration failed for $id" }
            } else { Disable-GameVideo $c $id }
        }
        $nextPoll = [datetime]::UtcNow.AddSeconds($PollSeconds)
        while ([datetime]::UtcNow -lt $nextPoll) {
            foreach ($id in $copies.Keys) {
                try { Update-GameVideo $copies[$id] $id } catch {
                    Write-Warning "Video unavailable for $id. Keeping 3D."
                    Disable-GameVideo $copies[$id] $id
                }
            }
            Start-Sleep -Milliseconds 500
        }
    }
    Write-Host "stopping after $Hours h (-Hours)"
} finally {
    foreach ($id in @($copies.Keys)) { Stop-Copy $id }
}
