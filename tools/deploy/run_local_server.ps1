# Runs the online server on this Windows PC (instead of a VM): the match server
# (accounts, stats, roster packs, game tunnel) and the Blaze server, each in its
# own console window. Players on the internet need the router to forward
# TCP 8470, 42124, 16767 and UDP 47801 to this PC (tools/deploy/README.md).
#
#   powershell -ExecutionPolicy Bypass -File tools\deploy\run_local_server.ps1
#     -RosterPack <file>  roster pack the launcher offers (default out\matchserver\latest.nhlpack)
#     -OpenFirewall       add the Windows Firewall rules (asks for admin once)
param(
    [string]$RosterPack = "out\matchserver\latest.nhlpack",
    [switch]$OpenFirewall
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$data = Join-Path $repo "out\server-local"
New-Item -ItemType Directory -Force (Join-Path $data "blaze"), (Join-Path $data "match") | Out-Null

$blazeExe = Join-Path $repo "tools\blazeserver\bin\Debug\net8.0\blazeserver.exe"
if (-not (Test-Path $blazeExe)) {
    dotnet build (Join-Path $repo "tools\blazeserver") -v q
    if ($LASTEXITCODE) { throw "building the Blaze server failed" }
}
$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $python) { throw "Python 3.10+ is needed for the match server" }

$keyFile = Join-Path $data "server.key"
if (-not (Test-Path $keyFile)) {
    $bytes = New-Object byte[] 24
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    [IO.File]::WriteAllText($keyFile, (($bytes | ForEach-Object { $_.ToString("x2") }) -join ""))
}
$config = Join-Path $data "blaze\zamboni-config.yml"
if (-not (Test-Path $config)) {
    @"
CoreServerIp: auto
LogLevel: Info
ZamboniTopology: PeerHosted
StartLocalGameServerProvider: false
MatchServerUrl: http://127.0.0.1:8470
MatchServerKey: $([IO.File]::ReadAllText($keyFile))
NewsTitle: NHL Legacy Online
NewsText: Welcome! Ranked Quick Match pairs you with players who have the same rosters.
"@ | Set-Content -Encoding ascii $config
}

if ($OpenFirewall) {
    $rules = @(
        "netsh advfirewall firewall add rule name=`"NHL Legacy server TCP`" dir=in action=allow protocol=TCP localport=8470,42124,16767",
        "netsh advfirewall firewall add rule name=`"NHL Legacy server UDP`" dir=in action=allow protocol=UDP localport=47801"
    ) -join " & "
    Start-Process cmd -Verb RunAs -Wait -ArgumentList "/c $rules"
}

$pack = if ([IO.Path]::IsPathRooted($RosterPack)) { $RosterPack } else { Join-Path $repo $RosterPack }
$matchArgs = "-u `"$repo\tools\matchserver\matchserver.py`" --db `"$data\match\matchserver.db`" " +
             "--server-key-file `"$keyFile`"" + $(if (Test-Path $pack) { " --rosters `"$pack`"" } else { "" })
Start-Process -FilePath $python -ArgumentList $matchArgs -WorkingDirectory (Join-Path $data "match")
Start-Process -FilePath $blazeExe -WorkingDirectory (Join-Path $data "blaze")
Write-Host "Started the match server (TCP 8470, UDP 47801) and the Blaze server (TCP 42124, 16767)."
Write-Host "Close their two windows to stop them. Data: $data"
