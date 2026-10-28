# Same-PC native-online test: launches one or two copies of the dev build in the
# game's own EA online mode (NHL_ONLINE, src/online/online.h). Copy N gets
# address 127.0.0.(N+1), profile name Player<N>, and its own user-data + cache dirs,
# so both can bind the game's fixed ports and log in as different users. The
# Blaze server (tools/blazeserver) must be running on -Server.
# (127.0.0.1 is left out: DirtySock puts 127.0.0.1 on the wire for the remote
# peer, and online.cpp only redirects it on copies that are not 127.0.0.1.)
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\online_local.ps1 -GameRoot "C:\...\NHL Legacy\game"
#   -Count <1|2>      copies to start (default 2)
#   -Server <ipv4>    Blaze server address (default 127.0.0.1)
#   -Trace <0|1|2>    NHL_ONLINE_TRACE (2 = also per-packet calls)
#   -Tunnel <h:port>  route peer traffic through the match server's game tunnel
#   -Tickets t1,t2    game tickets (/api/game-ticket) of the accounts Player1 / Player2
#   -Accounts t1,t2   account sessions (NHL_ACCOUNT_TOKEN) of Player1 / Player2, for the
#                     F1 menu and the global chat on $env:NHL_MATCH_SERVER
#   -Only <N>         start only copy N (e.g. a second copy next to a running first)
#   -Pad <dir>        scripted pads (NHL_DEV_PAD): copy N reads <dir>\pN.txt
#   -DevPad           give each copy a scripted controller (src/dev_pad.cpp):
#                     out\online-local\p<N>\pad.txt
#   With two copies, only the window in front reads the controller.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [ValidateRange(1, 2)][int]$Count = 2,
    [string]$Server = "127.0.0.1",
    [int]$Trace = 1,
    [string]$Tunnel = "",
    [string]$Tickets = "",
    [string]$Accounts = "",
    [int]$Only = 0,
    [string]$Pad = "",
    [switch]$DevPad
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$exePath = Join-Path $repo $Exe
if (-not (Test-Path $exePath)) { throw "dev build not found: $exePath (run scripts\_game_ffx_build.bat)" }
$runRoot = Join-Path $repo "out\online-local"

Remove-Item Env:NHL_NETPLAY -ErrorAction SilentlyContinue
for ($i = 1; $i -le $Count; $i++) {
    if ($Only -and $i -ne $Only) { continue }
    $dir = Join-Path $runRoot "p$i"
    New-Item -ItemType Directory -Force (Join-Path $dir "user"), (Join-Path $dir "cache") | Out-Null
    $env:NHL_VK_BACKEND = "1"
    $env:NHL_ONLINE = "1"
    $env:NHL_ONLINE_SERVER = $Server
    $env:NHL_ONLINE_IP = "127.0.0.$($i + 1)"
    $env:NHL_ONLINE_TRACE = "$Trace"
    $env:NHL_ONLINE_TUNNEL = $Tunnel
    $env:NHL_PROFILE_NAME = "Player$i"
    $env:NHL_ONLINE_TICKET = if ($Tickets) { ($Tickets -split ",")[$i - 1] } else { "" }
    $env:NHL_ACCOUNT_TOKEN = if ($Accounts) { ($Accounts -split ",")[$i - 1] } else { "" }
    $env:NHL_INPUT_FOCUS = if ($Count -gt 1 -and -not $Pad) { "1" } else { "0" }
    if ($Pad) {
        $env:NHL_DEV_PAD = Join-Path $Pad "p$i.txt"
    } elseif ($DevPad) {
        $env:NHL_DEV_PAD = Join-Path $dir "pad.txt"
        Set-Content -Encoding ascii $env:NHL_DEV_PAD ""
    } else {
        Remove-Item Env:NHL_DEV_PAD -ErrorAction SilentlyContinue
    }
    Start-Process -FilePath $exePath -WorkingDirectory $dir -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"",
        "--user_data_root", "`"$(Join-Path $dir 'user')`"",
        "--cache_root", "`"$(Join-Path $dir 'cache')`"",
        "--log_file", "`"$(Join-Path $dir "nhllegacy_p$i.log")`""
    )
    Write-Host "[online-local] started Player$i at 127.0.0.$($i + 1) (cwd $dir)"
}
Write-Host "Logs land in $runRoot\p<N>\nhllegacy_p<N>.log"
