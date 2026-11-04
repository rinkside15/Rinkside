# Launch timing: boots a build, presses START as soon as the title takes it and
# reports game start -> title ready -> usable main menu, from the game's log.
#
#   powershell -File scripts\launch_time.ps1 -GameRoot "D:\NHL Legacy\game" -Dir <run dir>
#     -Exe <path>     build to time (default: the optimized build)
#     -Dir <dir>      holds cache\ and user\ (reused across runs: a warm launch)
#     -Fresh          empty cache\ and user\ first (a first launch)
#     -Env <k=v,...>  extra environment variables
#     -Tag <name>     log name under <Dir> (default: timestamp)
#     -ProfileHz <n>  also sample the game's threads (tools\boot_profile.py) into <Tag>.prof.txt
#
# The scripted pad (NHL_DEV_PAD) taps START every 0.3 s, each tap after a
# "[dev-pad] mark press" line, until the main menu is up. The title ignores START
# until it is ready; the press it took is the last one before the frontend
# reacts. With a new profile the boot screen is the language picker. Menus draw
# ~60 per frame, the main menu 85+ ([nhl-vk-fps] draws/frame, once a second).
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$Env = "",
    [string]$Tag = "",
    [switch]$Fresh,
    [int]$ProfileHz = 0,
    [int]$TimeoutSec = 180
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not $Tag) { $Tag = Get-Date -Format "yyyyMMdd-HHmmss" }
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"
if ($Fresh) { Remove-Item -Recurse -Force $cache, $user -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force $cache, $user | Out-Null
$log = Join-Path $Dir "$Tag.log"
$pad = Join-Path $Dir "$Tag.pad.txt"
Set-Content -Path $pad -Value ""
function Send([string[]]$lines) {
    for ($try = 1; ; $try++) {
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
    }
}
$env:NHL_VK_BACKEND = "1"
$env:NHL_DEV_PAD = $pad
foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
    $k, $v = $kv -split "=", 2
    Set-Item -Path "Env:$k" -Value $v
}
$gameArgs = @("--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList $gameArgs
$prof = $null
if ($ProfileHz) {
    $pa = "`"$(Join-Path $repo 'tools\boot_profile.py')`" record --pid $($p.Id) --hz $ProfileHz --seconds $TimeoutSec --out `"$(Join-Path $Dir "$Tag.prof.txt")`""
    $prof = Start-Process python -ArgumentList $pa -PassThru -WindowStyle Hidden
}
$deadline = (Get-Date).AddSeconds($TimeoutSec)
$menu = $false
try {
    $seen = 0   # log bytes already searched
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        Send @("mark press", "START 100")
        Start-Sleep -Milliseconds 300
        if (-not (Test-Path $log)) { continue }
        $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
        try { $f.Position = $seen; $new = (New-Object IO.StreamReader($f)).ReadToEnd(); $seen = $f.Length }
        finally { $f.Close() }
        if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
    }
    if ($menu) { Start-Sleep -Seconds 4; Send @("shot $Tag-menu"); Start-Sleep -Seconds 2 }
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    if ($prof -and -not $prof.WaitForExit(30000)) { $prof.Kill() }
}
if (-not $menu) { Write-Host "[launch] FAILED: no main menu within $TimeoutSec s ($log)"; exit 1 }
python (Join-Path $repo "tools\launch_time.py") $log
