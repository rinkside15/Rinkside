# Compare an offline presentation with the former stream clock and the normal clock.
# Needs a profile past first-run setup. No skip inputs are sent after starting lineups.
# Artifacts: per-run logs, screenshots, digests and result.txt. Local services only.
param(
    [string]$Exe = 'out\build\win-amd64-vk-ffx\nhllegacy.exe',
    [string]$GameRoot = 'out\build\win-amd64-vk-ffx\game',
    [string]$Profile = 'out\online-local\p1\user',
    [string]$ProfileName = 'Player1',
    [string]$Out = 'out\e2e\presentation-clock'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Out = [IO.Path]::GetFullPath((Join-Path $repo $Out))
$GameRoot = [IO.Path]::GetFullPath((Join-Path $repo $GameRoot))
$Profile = [IO.Path]::GetFullPath((Join-Path $repo $Profile))
if (-not (Test-Path $Profile)) { throw "Profile missing: $Profile" }
New-Item -ItemType Directory -Force $Out | Out-Null
$route = @('A', 'wait 4000', 'A', 'wait 8000', 'shot teams', 'A', 'wait 8000',
    'A', 'wait 10000', 'A', 'wait 8000', 'A', 'wait 45000', 'shot lineups', 'START')
foreach ($i in 1..18) { $route += @('wait 5000', "shot presentation_$i") }
$commands = Join-Path $Out 'route.txt'
Set-Content -Path $commands -Value $route -Encoding ascii
$results = @()
foreach ($case in @('old', 'default')) {
    # NHL_ONLINE=1 is also present when launcher users play offline. No public server.
    $envs = "NHL_PROFILE_NAME=$ProfileName,NHL_ONLINE=1,NHL_ONLINE_SERVER=127.0.0.254,NHL_PROBE=1,NHL_DET_TICKCLOCK=0,NHL_DET_CAMGATE=0"
    if ($case -eq 'old') { $envs += ',NHL_DET_SCRIPTCLOCK=1' }
    else { Remove-Item Env:NHL_DET_SCRIPTCLOCK -ErrorAction SilentlyContinue }
    & (Join-Path $PSScriptRoot 'menu_bench.ps1') -Exe $Exe -GameRoot $GameRoot -Dir $Out `
        -Profile $Profile -Commands $commands -Runs 1 -Tag $case -Env $envs -TimeoutSec 300
    $run = Join-Path $Out "$case-1"
    $digest = Get-ChildItem $run -Filter 'probe_digest_*.csv' | Select-Object -First 1
    $live = $digest -and [bool](Select-String -Path $digest.FullName -Pattern ',1$' | Select-Object -First 1)
    $log = Join-Path $run 'game.log'
    $loaded = [bool](Select-String -Path $log -SimpleMatch '[det] script clock: match load' | Select-Object -First 1)
    $clock = if ($case -eq 'old') { 'unconditional stream' } else { 'wall outside online queue' }
    $configured = [bool](Select-String -Path $log -SimpleMatch '[det] script clock: on' | Select-Object -First 1)
    $wall = [bool](Select-String -Path $log -SimpleMatch '[det] script clock domain: wall' | Select-Object -First 1)
    $configured = $configured -and ($wall -eq ($case -eq 'default'))
    $pass = $loaded -and $configured -and ($live -eq ($case -eq 'default'))
    $results += "$(if ($pass) { 'PASS' } else { 'FAIL' }) $case : loaded=$loaded; clock $clock configured=$configured; live play without skipping=$live"
}
$results | Set-Content (Join-Path $Out 'result.txt')
$results | Write-Host
if ($results -match '^FAIL') { throw 'Presentation clock regression failed; inspect artifacts.' }
