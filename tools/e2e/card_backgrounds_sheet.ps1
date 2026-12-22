# Player card backgrounds (online/client/ui/nhl_scorer_backgrounds.h), end to end in the game's own overlay:
# the background sheet (NHL_SCORER_BG_SHEET=1) draws every background, twelve to a page and a new page
# every six seconds, each as a scorer card and, under it, as a lobby player card (centrepiece in the
# picture square, text to its right). tools\content\card_previews\card_previews.py makes the same checks
# from the source without the game, on any machine, in seconds: run it first.
#
#   powershell -ExecutionPolicy Bypass -File tools\e2e\card_backgrounds_sheet.ps1 -GameRoot <game> [-Exe <build>]
# Output: out\e2e\card-backgrounds\ summary.txt (PASS/FAIL per check), sheet_<page>a.png + sheet_<page>b.png
# (1 s apart), one crop per background (cell_<id>.png), the game log.
# PASS: the sheet logged every id of kBackgrounds (read from the source); every cell differs from every
# other (no background draws the same as another, none draws nothing); every cell moves between its two
# shots (they are all animated); every page opened; each background's lobby card keeps to the vertex
# budget (one ImGui draw list holds 65535); no crash.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 25,
    [int]$VertexBudget = 4000
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\e2e\card-backgrounds"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$summary = Join-Path $out "summary.txt"
function Say([string]$s) { $line = "[card-backgrounds] $s"; Write-Host $line; Add-Content $summary $line }
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Say "a game copy is already running"; Verdict "no game running" $false; Add-Content $summary $verdicts; exit 1 }
$exePath = (Resolve-Path $Exe).Path

# The ids, in order, from the source (kBackgrounds rows: {"id", "Name", Draw, ...}).
$src = Get-Content -Raw (Join-Path $repo "online\client\ui\nhl_scorer_backgrounds.cpp")
$table = $src.Substring($src.IndexOf("constexpr Background kBackgrounds[]"))
$table = $table.Substring(0, $table.IndexOf("};"))
$ids = @([regex]::Matches($table, '\{"([a-z0-9_]+)", "') | ForEach-Object { $_.Groups[1].Value })
Say "kBackgrounds: $($ids.Count) ids: $($ids -join ',')"

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class CbWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[CbWin]::SetProcessDPIAware() | Out-Null
# The window as it shows, the overlay included (the dev pad's shot leaves the overlay out).
function WindowShot([string]$path) {
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { return $false }
    $p.Refresh(); $h = $p.MainWindowHandle
    $r = New-Object CbWin+RECT
    if ($h -eq 0 -or -not [CbWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return $false }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [CbWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
    return $true
}
# A fingerprint of a region: a 12x6 grid of average colours (each cell sampled 3x3).
function Print($bmp, [int]$x, [int]$y, [int]$w, [int]$h) {
    $cells = New-Object System.Collections.Generic.List[double]
    for ($gy = 0; $gy -lt 6; $gy++) { for ($gx = 0; $gx -lt 12; $gx++) {
        $r = 0; $g = 0; $b = 0
        for ($sy = 0; $sy -lt 3; $sy++) { for ($sx = 0; $sx -lt 3; $sx++) {
            $px = $bmp.GetPixel([Math]::Min($bmp.Width - 1, $x + [int](($gx + ($sx + 0.5) / 3) * $w / 12)),
                                [Math]::Min($bmp.Height - 1, $y + [int](($gy + ($sy + 0.5) / 3) * $h / 6)))
            $r += $px.R; $g += $px.G; $b += $px.B
        } }
        $cells.Add($r / 9); $cells.Add($g / 9); $cells.Add($b / 9)
    } }
    return ,$cells
}
function Differs($a, $b) { $d = 0; for ($i = 0; $i -lt $a.Count; $i++) { $d += [Math]::Abs($a[$i] - $b[$i]) }; return $d / $a.Count }
function LogText([string]$log) {
    try { $fs = [IO.File]::Open($log, "Open", "Read", "ReadWrite, Delete"); try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() } } catch { "" }
}

$ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
$iniBackup = if (Test-Path $ini) { Get-Content $ini } else { $null }
$keep = if ($iniBackup) { @($iniBackup | Where-Object { $_ -notmatch '^(display_mode|fullscreen|window_width|window_height)=' }) } else { @() }
# 1600x900: the sheet's cells need the room to tell apart.
Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "window_width=1600", "window_height=900"))
$game = $null
$envKeys = "NHL_SCORER_BG_SHEET", "NHL_VK_BACKEND", "NHL_INPUT_FOCUS", "NHL_MUTE", "NHL_FPS_CAP"
try {
    $env:NHL_VK_BACKEND = "1"; $env:NHL_INPUT_FOCUS = "0"; $env:NHL_MUTE = "1"; $env:NHL_FPS_CAP = "60"
    $env:NHL_SCORER_BG_SHEET = "1"
    $user = Join-Path $out "user"; New-Item -ItemType Directory -Force $user | Out-Null
    $seed = Join-Path $repo "out\online-local\p1\user"
    if (Test-Path $seed) { Copy-Item -Recurse "$seed\*" $user }  # past the first-run prompts
    $log = Join-Path $out "game.log"
    $game = Start-Process -FilePath $exePath -WorkingDirectory $out -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--log_file", "`"$log`"")
    Say "game pid $($game.Id), waiting up to $BootSec s for the sheet"
    $end = (Get-Date).AddSeconds($BootSec + 30)
    while ((Get-Date) -lt $end -and -not $game.HasExited -and (LogText $log) -notmatch "\[card-bg\] sheet:") { Start-Sleep -Seconds 1 }
    Start-Sleep -Seconds 3  # the window settles
    # Each page as it opens: two shots of it, 1.1 s apart, well inside its six seconds.
    $perPage = 12; $pages = [int][Math]::Ceiling($ids.Count / $perPage)
    $vertices = @{}; $shots = @{}
    $seen = [regex]::Matches((LogText $log), "\[card-bg\] sheet page (\d+) of").Count  # the one open now is half gone
    $end = (Get-Date).AddSeconds(6 * ($pages + 3))
    while ((Get-Date) -lt $end -and $shots.Count -lt $pages -and -not $game.HasExited) {
        $opened = [regex]::Matches((LogText $log), "\[card-bg\] sheet page (\d+) of \d+: ([a-z0-9_=,]+)")
        if ($opened.Count -le $seen) { Start-Sleep -Milliseconds 100; continue }
        $seen = $opened.Count
        $page = [int]$opened[$seen - 1].Groups[1].Value
        foreach ($pair in $opened[$seen - 1].Groups[2].Value.Split(",")) { $id, $n = $pair.Split("="); $vertices[$id] = [int]$n }
        if ($shots.ContainsKey($page)) { continue }
        Start-Sleep -Milliseconds 700
        $a = Join-Path $out "sheet_${page}a.png"; $b = Join-Path $out "sheet_${page}b.png"
        $shotA = WindowShot $a
        Start-Sleep -Milliseconds 1100
        if ($shotA -and (WindowShot $b)) { $shots[$page] = @($a, $b) }
    }
    $alive = -not $game.HasExited
    $m = [regex]::Match((LogText $log), "\[card-bg\] sheet: (\d+) backgrounds, (\d+)x(\d+): ([a-z0-9_,]+)")
    Verdict "the game stayed up" $alive
    Verdict "the sheet logged every kBackgrounds id in order" ($m.Success -and $m.Groups[4].Value -eq ($ids -join ",")) $(if ($m.Success) { $m.Groups[4].Value } else { "no [card-bg] sheet line" })
    Verdict "two screenshots of each of the $pages pages" ($shots.Count -eq $pages) "$($shots.Count) of $pages"
    # Vertices per lobby card: the game's ImGui holds 65535 vertices in one draw list (16-bit indices,
    # no vertex offsets) and the Team Play lobby draws a background per player, so each one keeps to
    # $VertexBudget (12 cards and their text fit).
    $over = @()
    foreach ($id in $ids) {
        Say "$id draws $($vertices[$id]) vertices"
        if (-not $vertices.ContainsKey($id) -or $vertices[$id] -gt $VertexBudget -or $vertices[$id] -le 0) { $over += "$id=$($vertices[$id])" }
    }
    Verdict "every background keeps to $VertexBudget vertices" ($over.Count -eq 0) ($over -join ", ")

    if ($m.Success -and $shots.Count -eq $pages) {
        $n = $ids.Count
        $printsA = @{}; $printsB = @{}
        foreach ($page in $shots.Keys) {
            # The sheet's layout (nhl_scorer_banner.cpp DrawBackgroundSheet), in the shot's pixels.
            $ba = [Drawing.Bitmap]::FromFile($shots[$page][0]); $bb = [Drawing.Bitmap]::FromFile($shots[$page][1])
            try {
                $W = $ba.Width; $H = $ba.Height
                $cols = 4; $rows = 3
                $cardW = 470; $cardH = 96; $lobbyW = 439; $lobbyH = 73; $cellH = $cardH + 12 + $lobbyH + 22
                $s = [Math]::Min($W / ($cols * ($cardW + 30)), $H / ($rows * $cellH + 10))
                $cw = ($cardW + 30) * $s; $ch = $cellH * $s
                $x0 = ($W - $cw * $cols) / 2; $y0 = ($H - $ch * $rows) / 2
                $first = ($page - 1) * $perPage
                for ($i = $first; $i -lt [Math]::Min($n, $first + $perPage); $i++) {
                    $k = $i - $first
                    $cx = $x0 + $cw * ($k % $cols) + 15 * $s; $cy = $y0 + $ch * [Math]::Floor($k / $cols)
                    # The scorer card's body right of the text (the background's own part) and the whole lobby card.
                    $bx = [int]($cx + $cardW * $s * 0.55); $by = [int]($cy + 26 * $s); $bw = [int]($cardW * $s * 0.25); $bh = [int](64 * $s)
                    $ly = [int]($cy + ($cardH + 12) * $s); $lw = [int]($cardW * $s); $lh = [int]($lobbyH * $s * $cardW / $lobbyW)
                    $printsA[$ids[$i]] = (Print $ba $bx $by $bw $bh) + (Print $ba ([int]$cx) $ly $lw $lh)
                    $printsB[$ids[$i]] = (Print $bb $bx $by $bw $bh) + (Print $bb ([int]$cx) $ly $lw $lh)
                    $crop = $ba.Clone((New-Object Drawing.Rectangle ([int]$cx), ([int]$cy), $lw, ([int]($ch - 2))), $ba.PixelFormat)
                    $crop.Save((Join-Path $out "cell_$($ids[$i]).png")); $crop.Dispose()
                }
            } finally { $ba.Dispose(); $bb.Dispose() }
        }
        # Every pair of backgrounds differs (average channel difference over the fingerprints).
        $same = @()
        for ($i = 0; $i -lt $n; $i++) { for ($j = $i + 1; $j -lt $n; $j++) {
            $d = Differs $printsA[$ids[$i]] $printsA[$ids[$j]]
            if ($d -lt 12) { $same += "$($ids[$i])~$($ids[$j]) ($([Math]::Round($d, 1)))" }
        } }
        Verdict "every background draws differently from every other" ($same.Count -eq 0) ($same -join ", ")
        # Every background is animated: its cell changes in 1.1 s.
        $still = @()
        foreach ($id in $ids) {
            $d = Differs $printsA[$id] $printsB[$id]
            Say ("{0}: moved {1:N2} between the shots" -f $id, $d)
            if ($d -lt 0.3) { $still += $id }
        }
        Verdict "every background animates" ($still.Count -eq 0) ($still -join ", ")
    }
} finally {
    if ($game -and -not $game.HasExited) { Stop-Process -Id $game.Id -Force -ErrorAction SilentlyContinue }
    foreach ($k in $envKeys) { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
    if ($null -ne $iniBackup) { Set-Content $ini -Encoding ascii -Value $iniBackup }
}
Add-Content $summary ""
Add-Content $summary $verdicts
Write-Host ($verdicts -join "`n")
if ($verdicts -match "^FAIL") { exit 1 }
