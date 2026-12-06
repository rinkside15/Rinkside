# Language memory check: boots a build twice on one user folder. Launch 1 starts from an
# empty folder, presses RIGHT <Right> times at the language picker and A to pick that
# language. Launch 2 must not show the picker. Both launches go on to the first menu
# (START from the legal screen on) and screenshot it. Launch 2 must also load the string table
# (fe\loc\nhl_<language>.db) launch 1 switched to, and launch 1's must not be English.
#
#   powershell -File scripts\e2e\language_test.ps1 -GameRoot "D:\NHL Legacy\game" -Dir <run dir>
#     -Exe <path>   build to test (default: the optimized build)
#     -Right <n>    RIGHT presses at the picker before A (default 1: the next language)
#     -Lock <file>  game window lock, created exclusively, deleted at the end ("" = none)
#
# Writes <Dir>\run1.log, run2.log and run<n>-picker.png / run<n>-menu.png, prints each
# launch's milestones (tools\analysis\launch_time.py) and exits 1 when a check fails.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [int]$Right = 1,
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$TimeoutSec = 150
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"
Remove-Item -Recurse -Force $cache, $user -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null

function Boot([string]$tag, [bool]$pick) {
    $log = Join-Path $Dir "$tag.log"; $pad = Join-Path $Dir "$tag.pad.txt"
    Set-Content -Path $pad -Value ""
    Remove-Item $log -ErrorAction SilentlyContinue
    $send = {
        param([string[]]$lines)
        for ($try = 1; ; $try++) {
            try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
            catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
        }
    }
    $env:NHL_VK_BACKEND = "1"; $env:NHL_DEV_PAD = $pad; $env:NHL_LOG_ASSET_OPENS = "1"
    $p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
        "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $picker = $false; $legal = $false; $menu = $false; $seen = 0
    try {
        while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 300
            if ($legal) { & $send @("START 100") }
            if (-not (Test-Path $log)) { continue }
            $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
            try { $f.Position = $seen; $new = (New-Object IO.StreamReader($f)).ReadToEnd(); $seen = $f.Length }
            finally { $f.Close() }
            if (-not $picker -and $new.Contains("languageselect.big")) {
                $picker = $true
                # The picker takes input once its intro has played (~2 s).
                $keys = @("wait 3000", "shot $tag-picker") + (@("RIGHT", "wait 500") * $(if ($pick) { $Right } else { 0 }))
                & $send ($keys + @("shot $tag-picked", "wait 300", "A"))
            }
            if ($new.Contains("[db-open] db\nhlng.db")) { $legal = $true }
            if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
        }
        if ($menu) { Start-Sleep -Seconds 4; & $send @("shot $tag-menu"); Start-Sleep -Seconds 2 }
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    }
    $times = python (Join-Path $repo "tools\analysis\launch_time.py") $log
    # The string table the menus use: the last fe\loc\nhl_<language>.db the game opened.
    $text = (Select-String -Path $log -Pattern '\[db-open\] fe\\loc\\(\w+)\.db' | Select-Object -Last 1).Matches.Groups[1].Value
    Write-Host "[language] $tag picker=$picker menu=$menu text=$text $times"
    return @{ picker = $picker; menu = $menu; text = $text }
}

if ($Lock) {
    $end = (Get-Date).AddMinutes(30)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch { if ((Get-Date) -gt $end) { throw "lock $Lock held for 30 min" }; Start-Sleep -Seconds 15 }
    }
}
try {
    $r1 = Boot "run1" $true
    $r2 = Boot "run2" $false
} finally {
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
}
$ok = $r1.picker -and $r1.menu -and $r2.menu -and -not $r2.picker -and $r2.text -eq $r1.text -and
    ($Right -eq 0 -or $r1.text -ne "nhl_eng_us")
Write-Host ("[language] {0}: launch 1 picker={1} text={2}, launch 2 picker={3} text={4} (screens in {5})" -f
    ($(if ($ok) { "PASS" } else { "FAIL" }), $r1.picker, $r1.text, $r2.picker, $r2.text, $Dir))
exit $(if ($ok) { 0 } else { 1 })
