# The online player cards' picture (the Team Play lobby's own card and the selected member's) shows
# the card's player's equipped card background, kept by the match server, instead of EA's avatar
# placeholder (src/lobby_pictures.h Cards, renderer/core/nhl_lobby_pictures.cpp). Starts the local
# servers and two copies (scripts\e2e\online_test.ps1 -Otp -Count 2). Before the games reach the
# menus it checks the match server's /api/card-backgrounds: a locked background is refused (403), an
# unknown one too (400); Player1 is granted tournament_champion (as an admin grant writes it) and
# equips it (200), and /api/players/Player1 names it. Both copies then go to EASHL > Lobby > Team Play
# Lobby; Player2's screen shows its own card (classic) and Player1's (tournament_champion).
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\lobby_card_background.ps1 -Out <dir>
#   -Exe <path>      game program, relative to the repo (default: the FFX build)
#   -GameRoot <dir>  game files (default: the game folder beside the program)
#   -Lock <file>     game window lock (default D:\rinkside-wt\game-run.lock)
#   -Window <WxH>    the copies' window size (default 1280x720, otherwise light settings; "" for the
#                    light 640x360 window, where the overlay's art and the game image don't line up,
#                    for the existing gamertag pictures too, so the picture checks can't be trusted)
# <Out>\summary.txt ends with PASS/FAIL per check; <Out>\p2_card_*.png are the cards' squares, 4x.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [string]$Window = "1280x720",
    [int]$Budget = 300
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$ol = Join-Path $repo "out\online-local"
$blazeLog = Join-Path $repo "out\online-test\blaze\blaze.log"
$db = Join-Path $repo "out\online-test\matchserver.db"
$api = "http://127.0.0.1:8470"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
New-Item -ItemType Directory -Force $Out | Out-Null
. (Join-Path $PSScriptRoot "logscan.ps1")
$summary = Join-Path $Out "summary.txt"
$clock = [Diagnostics.Stopwatch]::StartNew()
function Say([string]$s) {
    $line = "[card-bg {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
    Write-Host $line; Add-Content -Path $summary -Value $line
}
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
function LogOf([int]$n) { Join-Path $ol "p$n\nhllegacy_p$n.log" }
function LogSize([int]$n) { try { (Get-Item (LogOf $n) -ErrorAction Stop).Length } catch { 0 } }
function LogFrom([int]$n, [long]$from) {
    try {
        $fs = [IO.File]::Open((LogOf $n), "Open", "Read", "ReadWrite, Delete")
        try { $null = $fs.Seek($from, "Begin"); (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
    } catch { "" }
}
function Send([int]$n, [string[]]$lines) {
    $bytes = [Text.Encoding]::ASCII.GetBytes(($lines -join "`r`n") + "`r`n")
    for ($try = 1; ; $try++) {
        try {
            $fs = [IO.File]::Open((Join-Path $ol "p$n\pad.txt"), "Append", "Write", "ReadWrite, Delete")
            try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Dispose() }
            return
        } catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function Pause([double]$s) {
    if ($clock.Elapsed.TotalSeconds -ge $Budget) { throw "over the $Budget s budget" }
    Start-Sleep -Milliseconds ([int]($s * 1000))
}
function Blaze([string]$pattern) { [bool](LogMatch $blazeLog $pattern) }
function Draws([int]$n) { $m = LogMatch (LogOf $n) "draws/frame=(\d+)" -Last; if ($m) { [int]$m.Groups[1].Value } else { 0 } }
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $clock.Elapsed.TotalSeconds + $max
    while (-not (& $cond)) {
        if ($clock.Elapsed.TotalSeconds -ge $end) { foreach ($n in 1..2) { Send $n @("shot p_99_stuck") }; throw "no $what after $max s" }
        Pause 0.5
    }
    Say $what
}
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
}
function Press([int]$n, [string]$button, [string]$handled) {
    for ($try = 1; ; $try++) {
        $from = LogSize $n
        Send $n @($button)
        $end = $clock.Elapsed.TotalSeconds + 0.8
        while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom $n $from) -notmatch $handled) { Start-Sleep -Milliseconds 100 }
        if ((LogFrom $n $from) -match $handled) { break }
        if ($try -ge 10) { throw "Player$n never took $button" }
    }
}
# EASHL > Lobby > Team Play Lobby, from the welcome screen.
function ToRoom([int]$n) {
    Until "Player$n at the welcome" 60 { (LogFrom $n 0) -match "\[asset-open\] \S*\\welcomebackscreen\.big[\s\S]*onAnimateInComplete" }
    Go "Player$n in the main menu" $n @("A") "Flow menu change: true"
    Press $n "DOWN" "mainMenuItems::handleEvent"
    Pause 1
    Press $n "DOWN" "mainMenuItems::handleEvent"
    Go "Player$n at the room list" $n @("wait 500", "A") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete"
    Go "Player$n in the room" $n @("wait 1500", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
}

# One match server call: its HTTP status and JSON body.
function Api([string]$method, [string]$path, $body = $null, [string]$token = "") {
    $h = @{}
    if ($token) { $h.Authorization = "Bearer $token" }
    try {
        $a = @{ Uri = "$api$path"; Method = $method; Headers = $h; ContentType = "application/json"; UseBasicParsing = $true }
        if ($null -ne $body) { $a.Body = ($body | ConvertTo-Json -Compress) }
        $r = Invoke-WebRequest @a
        return @{ status = [int]$r.StatusCode; body = ($r.Content | ConvertFrom-Json) }
    } catch {
        $resp = $_.Exception.Response
        if (-not $resp) { return @{ status = 0; body = $null } }
        $text = (New-Object IO.StreamReader $resp.GetResponseStream()).ReadToEnd()
        return @{ status = [int]$resp.StatusCode; body = $(try { $text | ConvertFrom-Json } catch { $text }) }
    }
}
# A copy's window as it is shown, overlay included (PrintWindow).
function Capture([int]$id, [string]$path) {
    if (-not ("CbWin" -as [type])) {
        Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class CbWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
    }
    [CbWin]::SetProcessDPIAware() | Out-Null
    $proc = Get-Process -Id $id -ErrorAction SilentlyContinue
    if (-not $proc) { return }
    $h = $proc.MainWindowHandle
    $r = New-Object CbWin+RECT
    if ($h -eq 0 -or -not [CbWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [CbWin]::PrintWindow($h, $dc, 3) | Out-Null  # client area, full content
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
}
# The average colour of a square of a screenshot (1280x720 menu space), and a 4x copy of it.
Add-Type -AssemblyName System.Drawing
function Square([string]$png, [int[]]$r, [string]$copy) {
    $bmp = [Drawing.Bitmap]::FromFile($png)
    try {
        $k = $bmp.Width / 1280.0
        $x0 = [int]($r[0] * $k); $y0 = [int]($r[1] * $k); $x1 = [int]($r[2] * $k); $y1 = [int]($r[3] * $k)
        $sum = @(0, 0, 0); $n = 0
        for ($y = $y0 + 4; $y -lt $y1 - 4; $y += 2) { for ($x = $x0 + 4; $x -lt $x1 - 4; $x += 2) {
            $c = $bmp.GetPixel($x, $y); $sum[0] += $c.R; $sum[1] += $c.G; $sum[2] += $c.B; $n++ } }
        $w = $x1 - $x0; $h = $y1 - $y0
        $big = New-Object Drawing.Bitmap ([int]($w * 4)), ([int]($h * 4))
        $g = [Drawing.Graphics]::FromImage($big); $g.InterpolationMode = "NearestNeighbor"
        $g.DrawImage($bmp, (New-Object Drawing.Rectangle 0, 0, ($w * 4), ($h * 4)), (New-Object Drawing.Rectangle $x0, $y0, $w, $h), "Pixel")
        $g.Dispose(); $big.Save($copy); $big.Dispose()
        return @([int]($sum[0] / $n), [int]($sum[1] / $n), [int]($sum[2] / $n))
    } finally { $bmp.Dispose() }
}

if ($Lock) {
    # Its folder first (otherwise every attempt fails as if held), and a deadline: a rig that
    # crashed leaves the file behind.
    if (Split-Path $Lock) { New-Item -ItemType Directory -Force (Split-Path $Lock) | Out-Null }
    $lockEnd = (Get-Date).AddHours(2)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch {
            if ((Get-Date) -gt $lockEnd) { throw "lock $Lock held for 2 h (delete it if no rig runs)" }
            Write-Host "[card-bg] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}

Set-Content -Path $summary -Value ("lobby_card_background.ps1 at {0:yyyy-MM-dd HH:mm:ss}, exe {1}, game {2}" -f (Get-Date), $Exe, $GameRoot)
$ok = $false
$pids = @{}
try {
    foreach ($n in 1..2) { Remove-Item (Join-Path $ol "p$n\*.png"), (LogOf $n) -ErrorAction SilentlyContinue }
    $env:NHL_FPS_CAP = "60"
    $env:NHL_APT_TRACE = "1"
    $env:NHL_FAST_BOOT = "4"
    $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_TEST_LIGHT = "1"
    if ($Window) {  # the light copies' settings, but this window size
        $env:NHL_TEST_LIGHT = "0"
        $env:NHL_VK_FULLSCREEN = "0"; $env:NHL_VK_WINDOW = $Window; $env:NHL_VK_SS = "1"
        $env:NHL_VK_SHADOW_FILTER = "0"; $env:NHL_VK_SHADOW_BLUR = "0"
    }
    $env:NHL_LOBBY_PICTURES_LOG = "1"
    Remove-Item Env:NHL_SCORER_BANNER_BG, Env:NHL_CARD_BACKGROUNDS -ErrorAction SilentlyContinue
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -Count 2 -Exe $Exe -GameRoot $GameRoot | Out-Null
    foreach ($p in Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'") {
        foreach ($n in 1..2) { if ($p.CommandLine -like "*online-local\p$n\user*") { $pids[$n] = $p.ProcessId } }
    }
    Say "started"

    # The match server keeps and checks the backgrounds.
    $token = (Api POST "/api/login" @{ username = "Player1"; password = "online-test" }).body.token
    $r = Api POST "/api/card-backgrounds" @{ id = "neon" } $token
    Verdict "server refuses a locked background" ($r.status -eq 403 -or $r.status -eq 503) "$($r.status) $($r.body | ConvertTo-Json -Compress)"
    $r = Api POST "/api/card-backgrounds" @{ id = "no_such" } $token
    Verdict "server refuses an unknown background" ($r.status -eq 400) "$($r.status)"
    $r = Api POST "/api/card-backgrounds" @{ id = "classic" }
    Verdict "server wants a signed-in player" ($r.status -eq 401) "$($r.status)"
    # An admin's grant (POST /api/admin/players/<name>/grant-card) writes this; the admin sign-in needs Discord.
    $grant = Join-Path $Out "grant.py"
    Set-Content -Path $grant -Encoding ascii -Value @(
        "import sqlite3, sys",
        "c = sqlite3.connect(sys.argv[1])",
        "c.execute(""INSERT INTO scorer_cards (user_id, card, granted) SELECT id, 'tournament_champion', 0 FROM users WHERE username = 'Player1'"")",
        "c.commit()")
    & py -I $grant $db
    $r = Api GET "/api/card-backgrounds" $null $token
    $champ = @($r.body.backgrounds | Where-Object { $_.id -eq "tournament_champion" })
    Verdict "server lists the grant as unlocked" ($champ.Count -eq 1 -and $champ[0].unlocked) ($champ | ConvertTo-Json -Compress)
    $r = Api POST "/api/card-backgrounds" @{ id = "tournament_champion" } $token
    Verdict "server equips an unlocked background" ($r.status -eq 200) "$($r.status)"
    $r = Api GET "/api/players/Player1"
    Verdict "Player1's profile names it" ($r.body.card_bg -eq "tournament_champion") "$($r.body.card_bg)"

    $last = @{ 1 = -9; 2 = -9 }
    Until "past the title" 150 {
        foreach ($n in 1..2) {
            if (-not (LogMatch (LogOf $n) "\[db-open\] db\\nhlng\.db")) { Send $n @("A 100"); continue }
            $d = Draws $n
            if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) { Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds }
        }
        @(1..2 | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
    }
    Until "signed in" 120 { (Blaze "Player1: logged in") -and (Blaze "Player2: logged in") }
    ToRoom 2
    ToRoom 1
    Until "Player2 sees both cards" 40 {
        ((LogFrom 2 0) -match "\[card-bg\] Player1 shows") -and ((LogFrom 2 0) -match "\[card-bg\] Player2 shows")
    }
    Pause 3
    # The window as shown (the overlay's art is not in the game's own image, which `shot` writes).
    foreach ($n in 1..2) { Capture $pids[$n] (Join-Path $Out "p${n}_01_cards.png") }
    $ok = $true
} catch {
    Say "stopped: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    foreach ($id in $pids.Values) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Seconds 2
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Copy-Item (LogOf 1), (LogOf 2), $blazeLog $Out -ErrorAction SilentlyContinue
    foreach ($n in 1..2) {
        foreach ($png in Get-ChildItem (Join-Path $ol "p$n\p_*.png") -ErrorAction SilentlyContinue) {
            Move-Item $png.FullName (Join-Path $Out ("p$n" + $png.Name.Substring(1))) -Force
        }
    }
}
# What each copy drew on which card (the overlay logs a card's background when it changes).
$p2 = LogFrom 2 0
$p1 = LogFrom 1 0
$m = [regex]::Matches($p2, "\[card-bg\] Player1 shows (\S+)"); $p2sees1 = if ($m.Count) { $m[$m.Count - 1].Groups[1].Value } else { "" }
$m = [regex]::Matches($p2, "\[card-bg\] Player2 shows (\S+)"); $p2sees2 = if ($m.Count) { $m[$m.Count - 1].Groups[1].Value } else { "" }
$m = [regex]::Matches($p1, "\[card-bg\] Player1 shows (\S+)"); $p1sees1 = if ($m.Count) { $m[$m.Count - 1].Groups[1].Value } else { "" }
Verdict "Player2's screen: Player1's card shows Player1's equipped background" ($p2sees1 -eq "tournament_champion") $p2sees1
Verdict "Player2's screen: its own card shows classic" ($p2sees2 -eq "classic") $p2sees2
Verdict "Player1's screen: its own card shows its equipped background" ($p1sees1 -eq "tournament_champion") $p1sees1
# Over the whole card, the card's text drawn again: gamertag, PTS and points, W-L-OTL, GP and games.
$m = [regex]::Matches($p2, "\[card-bg\] Player1 shows \S+ \((\d+) texts\)"); $texts1 = if ($m.Count) { [int]$m[$m.Count - 1].Groups[1].Value } else { 0 }
$m = [regex]::Matches($p2, "\[card-bg\] Player2 shows \S+ \((\d+) texts\)"); $texts2 = if ($m.Count) { [int]$m[$m.Count - 1].Groups[1].Value } else { 0 }
Verdict "Player2's screen: both cards' 6 texts drawn over the background" ($texts1 -eq 6 -and $texts2 -eq 6) "Player1 $texts1, Player2 $texts2"
# The pictures: the squares where the cards are (logged by NHL_LOBBY_PICTURES_LOG) are no longer
# EA's grey-white placeholder, and the two backgrounds differ.
$shot = Join-Path $Out "p2_01_cards.png"
$squares = [regex]::Matches($p2, "\[card-bg\] card (\S+) square ([\d.]+),([\d.]+)-([\d.]+),([\d.]+)")
$colours = @{}
if (Test-Path $shot) {
    foreach ($s in $squares) {
        $who = $s.Groups[1].Value
        if ($colours.ContainsKey($who)) { continue }
        $r = @([int][double]$s.Groups[2].Value, [int][double]$s.Groups[3].Value, [int][double]$s.Groups[4].Value, [int][double]$s.Groups[5].Value)
        $colours[$who] = Square $shot $r (Join-Path $Out "p2_card_$who.png")
    }
}
$c1 = $colours["Player1"]; $c2 = $colours["Player2"]
# EA's placeholder: a light grey-white disc with red and blue lettering, about 99,99,107 on average
# over the square; the backgrounds are darker or coloured. Measured on 2026-12-13's runs.
$placeholder = { param($c) $c -and ($c[0] + $c[1] + $c[2]) -gt 250 -and [math]::Abs($c[0] - $c[2]) -lt 25 -and [math]::Abs($c[1] - $c[2]) -lt 25 }
Verdict "both card squares found on Player2's screenshot" ($c1 -and $c2) "Player1 $($c1 -join ',') Player2 $($c2 -join ',')"
Verdict "neither square is EA's light placeholder" ($c1 -and $c2 -and -not (& $placeholder $c1) -and -not (& $placeholder $c2))
Verdict "the two cards' backgrounds look different" ($c1 -and $c2 -and ([math]::Abs($c1[0] - $c2[0]) + [math]::Abs($c1[1] - $c2[1]) + [math]::Abs($c1[2] - $c2[2])) -gt 30)
Verdict "run completed" $ok
Add-Content -Path $summary -Value ""
Add-Content -Path $summary -Value $verdicts
Write-Host ($verdicts -join "`n")
