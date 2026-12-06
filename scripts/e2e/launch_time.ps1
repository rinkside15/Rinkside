# Launch timing: boots a build, presses START as soon as the title takes it and
# reports game start -> title ready -> usable main menu, from the game's log.
#
#   powershell -File scripts\e2e\launch_time.ps1 -GameRoot "D:\NHL Legacy\game" -Dir <run dir>
#     -Exe <path>     build to time (default: the optimized build)
#     -Dir <dir>      holds cache\ and user\ (reused across runs: a warm launch)
#     -Fresh          empty cache\ and user\ first (a first launch)
#     -Env <k=v,...>  extra environment variables
#     -Tag <name>     log name under <Dir> (default: timestamp)
#
# The scripted pad (NHL_DEV_PAD) taps a button every 0.3 s until the main menu is
# up, as a player would: A at the language picker (it ignores START and only moves
# on by itself after ~30 s), then START from the legal screen on (the game opens
# db\nhlng.db there). Screens are found from NHL_LOG_ASSET_OPENS lines. Menus draw
# ~60 per frame, the main menu 85+ ([nhl-vk-fps] draws/frame, once a second).
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Env = "",
    [string]$Tag = "",
    [switch]$Fresh,
    [int]$TimeoutSec = 180
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not $Tag) { $Tag = Get-Date -Format "yyyyMMdd-HHmmss" }
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"
if ($Fresh) { Remove-Item -Recurse -Force $cache, $user -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force $cache, $user | Out-Null
$log = Join-Path $Dir "$Tag.log"
$pad = Join-Path $Dir "$Tag.pad.txt"
Set-Content -Path $pad -Value ""
Remove-Item $log -ErrorAction SilentlyContinue  # a stale log would be read as this run's
function Send([string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
    }
}
$env:NHL_VK_BACKEND = "1"
$env:NHL_DEV_PAD = $pad
$env:NHL_LOG_ASSET_OPENS = "1"
foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
    $k, $v = $kv -split "=", 2
    Set-Item -Path "Env:$k" -Value $v
}
$gameArgs = @("--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList $gameArgs
$deadline = (Get-Date).AddSeconds($TimeoutSec)
$menu = $false
try {
    $seen = 0   # log bytes already searched
    $button = "A"
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        Send @("mark press", "$button 100")
        Start-Sleep -Milliseconds 300
        if (-not (Test-Path $log)) { continue }
        $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
        try { $f.Position = $seen; $new = (New-Object IO.StreamReader($f)).ReadToEnd(); $seen = $f.Length }
        finally { $f.Close() }
        if ($new.Contains("[db-open] db\nhlng.db")) { $button = "START" }
        if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
    }
    if ($menu) { Start-Sleep -Seconds 4; Send @("shot $Tag-menu"); Start-Sleep -Seconds 2 }
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
}
if (-not $menu) { Write-Host "[launch] FAILED: no main menu within $TimeoutSec s ($log)"; exit 1 }
python (Join-Path $repo "tools\analysis\launch_time.py") $log
