# EASHL player level badge (online/client/ui/nhl_level_badge.h), end to end in the game's own overlay:
#   1. the badge sheet (NHL_LEVEL_BADGE_SHEET=1): every tier's badge in a grid -> 1_sheet.png
#   2. the scorer card's badge for each tier: NHL_SCORER_BANNER_TEST=Player1 shows a card every 7 s,
#      NHL_SCORER_BANNER_LEVEL=cycle gives them levels 1, 20, 40, 60, 80, 100 -> 2_card_lvl<N>.png
#   3. the F1 menu's Profile tab, its level row for a forced line (level 47, 300 of 1320 XP;
#      NHL_SCORER_CARD_PROGRESS) -> 3_profile.png
# A local match server signs Player1 in (the Profile tab needs an account); no Blaze.
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\level_badge_test.ps1 -GameRoot <game> [-Exe <build>]
# Output: out\e2e\level-badge\ summary.txt (PASS/FAIL per check), the PNGs, game logs.
# PASS: the sheet logged its 21 badges; a card logged each of the six levels and was placed on screen;
# each card shot differs from the last (the badge changed); the Profile tab logged level 47's row.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 25,
    [int]$MenuWaitSec = 70
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\e2e\level-badge"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$summary = Join-Path $out "summary.txt"
function Say([string]$s) { $line = "[level-badge] $s"; Write-Host $line; Add-Content $summary $line }
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Say "a game copy is already running"; Verdict "no game running" $false; Add-Content $summary $verdicts; exit 1 }
$exePath = (Resolve-Path $Exe).Path

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class LbWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[LbWin]::SetProcessDPIAware() | Out-Null
# The window as it shows, the overlay included (the dev pad's shot leaves the overlay out).
function WindowShot([string]$path) {
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { return $false }
    $p.Refresh(); $h = $p.MainWindowHandle
    $r = New-Object LbWin+RECT
    if ($h -eq 0 -or -not [LbWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return $false }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [LbWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
    return $true
}
# A coarse fingerprint of a region (8x8 grid of average colours): two shots of different badges differ.
function Print([string]$path, [int]$x, [int]$y, [int]$w, [int]$h) {
    $bmp = [Drawing.Bitmap]::FromFile($path)
    try {
        $cells = @()
        for ($gy = 0; $gy -lt 8; $gy++) { for ($gx = 0; $gx -lt 8; $gx++) {
            $px = $bmp.GetPixel([Math]::Min($bmp.Width - 1, $x + [int](($gx + 0.5) * $w / 8)), [Math]::Min($bmp.Height - 1, $y + [int](($gy + 0.5) * $h / 8)))
            $cells += $px.R + $px.G + $px.B
        } }
        return ,$cells
    } finally { $bmp.Dispose() }
}
function Differs($a, $b) { $d = 0; for ($i = 0; $i -lt $a.Count; $i++) { $d += [Math]::Abs($a[$i] - $b[$i]) }; return $d / $a.Count }
function LogText([string]$log) {
    try { $fs = [IO.File]::Open($log, "Open", "Read", "ReadWrite, Delete"); try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() } } catch { "" }
}

$ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
$iniBackup = if (Test-Path $ini) { Get-Content $ini } else { $null }
$keep = if ($iniBackup) { @($iniBackup | Where-Object { $_ -notmatch '^(display_mode|fullscreen|window_width|window_height)=' }) } else { @() }
Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "window_width=1280", "window_height=720"))
$started = @()
$envKeys = "NHL_LEVEL_BADGE_SHEET", "NHL_SCORER_BANNER_TEST", "NHL_SCORER_BANNER_TEST_SECONDS", "NHL_SCORER_BANNER_LEVEL",
           "NHL_SCORER_CARD_PROGRESS", "NHL_PROFILE_NAME", "NHL_ACCOUNT_TOKEN", "NHL_MATCH_SERVER", "NHL_DEV_PAD"
function StartGame([string]$name) {
    $user = Join-Path $out "user-$name"; New-Item -ItemType Directory -Force $user | Out-Null
    $seed = Join-Path $repo "out\online-local\p1\user"
    if (Test-Path $seed) { Copy-Item -Recurse "$seed\*" $user }  # past the first-run prompts
    $log = Join-Path $out "game-$name.log"
    $g = Start-Process -FilePath $exePath -WorkingDirectory $out -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--log_file", "`"$log`"")
    $script:started += $g
    return @{ proc = $g; log = $log }
}
function StopGame($g) { if ($g -and -not $g.proc.HasExited) { Stop-Process -Id $g.proc.Id -Force -ErrorAction SilentlyContinue }; Start-Sleep -Seconds 2 }

try {
    $env:NHL_VK_BACKEND = "1"; $env:NHL_INPUT_FOCUS = "0"; $env:NHL_MUTE = "1"; $env:NHL_FPS_CAP = "60"

    # 1. The sheet.
    $env:NHL_LEVEL_BADGE_SHEET = "1"
    $g = StartGame "sheet"
    Say "sheet: game pid $($g.proc.Id), waiting $BootSec s"
    Start-Sleep -Seconds $BootSec
    $sheetShot = Join-Path $out "1_sheet.png"
    WindowShot $sheetShot | Out-Null
    StopGame $g
    $m = [regex]::Match((LogText $g.log), "\[level-badge\] sheet: (\d+) badges")
    Verdict "the sheet drew every tier's badges (21)" ($m.Success -and $m.Groups[1].Value -eq "21") $(if ($m.Success) { "$($m.Groups[1].Value) badges" } else { "no [level-badge] line" })
    Verdict "sheet screenshot written" (Test-Path $sheetShot)
    Remove-Item Env:NHL_LEVEL_BADGE_SHEET

    # 2 + 3. A match server with Player1, the game signed in, cards every 7 s, a forced line.
    $srv = Join-Path $out "server"; New-Item -ItemType Directory -Force $srv | Out-Null
    $started += Start-Process -FilePath python -PassThru -WindowStyle Hidden -ArgumentList @(
        "-B", "`"$repo\online\matchserver\matchserver.py`"", "--db", "`"$srv\matchserver.db`"", "--host", "127.0.0.1",
        "--server-key", "level-badge-key", "--no-discord-bot") `
        -RedirectStandardError (Join-Path $srv "matchserver.log") -RedirectStandardOutput (Join-Path $srv "matchserver.out")
    $api = "http://127.0.0.1:8470"
    for ($i = 0; $i -lt 50; $i++) { try { Invoke-RestMethod "$api/api/modes" -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 } }
    $account = @{ username = "Player1"; password = "level-badge" } | ConvertTo-Json
    Invoke-RestMethod "$api/api/register" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account | Out-Null
    $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account).token
    if (-not $token) { throw "no login token from the match server" }
    $pad = Join-Path $out "pad.txt"; Set-Content $pad ""
    $env:NHL_PROFILE_NAME = "Player1"; $env:NHL_ACCOUNT_TOKEN = $token; $env:NHL_MATCH_SERVER = $api; $env:NHL_DEV_PAD = $pad
    $env:NHL_SCORER_BANNER_TEST = "Player1"; $env:NHL_SCORER_BANNER_TEST_SECONDS = "7"; $env:NHL_SCORER_BANNER_LEVEL = "cycle"
    $env:NHL_SCORER_CARD_PROGRESS = "25,12,30,40,70,47,300,1320"
    $g = StartGame "cards"
    Say "cards: game pid $($g.proc.Id)"
    $levels = 1, 20, 40, 60, 80, 100
    $seen = @{}
    $end = (Get-Date).AddSeconds($MenuWaitSec + 60)
    while ($seen.Count -lt $levels.Count -and (Get-Date) -lt $end) {
        foreach ($lv in $levels) {
            if ($seen.ContainsKey($lv)) { continue }
            if ((LogText $g.log) -match "\[scorer-banner\] Player1 scored \(goal \d+ this game\): .* LVL $lv\b") {
                Start-Sleep -Milliseconds 1500  # popped in, not fading
                $shot = Join-Path $out ("2_card_lvl{0:D3}.png" -f $lv)
                WindowShot $shot | Out-Null
                $seen[$lv] = $shot
                Say "card with level $lv"
            }
        }
        Start-Sleep -Milliseconds 200
    }
    foreach ($lv in $levels) { Verdict "a scorer card showed level $lv" $seen.ContainsKey($lv) }
    $placed = [regex]::Match((LogText $g.log), "\[scorer-banner\] card at x (\d+) y (\d+) w (\d+) h (\d+)")
    Verdict "the card was placed on screen" $placed.Success $(if ($placed.Success) { $placed.Value })
    if ($placed.Success -and $seen.Count -eq $levels.Count) {
        # The badge: the right of the card's body.
        $x = [int]$placed.Groups[1].Value; $y = [int]$placed.Groups[2].Value; $w = [int]$placed.Groups[3].Value; $h = [int]$placed.Groups[4].Value
        $prints = @($levels | ForEach-Object { , (Print $seen[$_] ($x + $w - [int]($h * 1.1)) $y ([int]($h * 1.1)) $h) })
        for ($i = 1; $i -lt $levels.Count; $i++) {
            $d = Differs $prints[$i - 1] $prints[$i]
            Verdict ("badge at level {0} differs from level {1}" -f $levels[$i], $levels[$i - 1]) ($d -gt 12) ("mean change {0:N1}" -f $d)
        }
    }
    # 3. F1 menu > Profile (RB twice), its level row.
    # D-pad down twice scrolls the page to the level row (over the scorer card picker).
    Add-Content $pad "GUIDE`nwait 1500`nRB`nwait 600`nRB`nwait 2000`nDOWN`nwait 400`nDOWN`nwait 2000"
    Start-Sleep -Seconds 9
    WindowShot (Join-Path $out "3_profile.png") | Out-Null
    $row = [regex]::Match((LogText $g.log), "\[player-level\] profile shows level (.*)")
    Verdict "the Profile tab shows level 47, 300 / 1320 XP to level 48" ($row.Success -and $row.Groups[1].Value.Trim() -eq "47 300 / 1320 XP to level 48") $(if ($row.Success) { $row.Groups[1].Value } else { "no [player-level] line" })
    StopGame $g
} catch {
    Say "error: $_"
    Verdict "run completed" $false "$_"
} finally {
    foreach ($p in $started) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    foreach ($k in $envKeys) { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
    if ($null -ne $iniBackup) { Set-Content $ini -Encoding ascii -Value $iniBackup }
}
Add-Content $summary ""
Add-Content $summary $verdicts
Write-Host ($verdicts -join "`n")
if ($verdicts -match "^FAIL") { exit 1 }
