# The secret card background (Piracy Screen), end to end: a fresh local match server with a signed-in
# test account, the game at the main menu, and the scripted pad doing what a player would:
#   1. F1 > Profile, Y through every scorer card: the secret one is not among them (no padlock, no hint);
#   2. F1 shut, the Konami code in the game's menus (an extra UP first: the code still counts);
#   3. the reveal card shows; the server lists the background as unlocked;
#   4. the game restarted, F1 > Profile: it is listed now, X equips it, the server profile names it.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File tools\e2e\konami_card_test.ps1 -GameRoot <game> [-Exe <build>]
#
# Output: out\e2e\konami-card\ summary.txt (one PASS/FAIL line per check, then "result: PASS" or
# "result: FAIL: ..."), 1_hidden.png (Profile before), 2_reveal.png + 3_reveal.png (the unlock card),
# 4_listed.png (Profile after, the secret on view), 5_equipped.png, game.log + game2.log (the two
# copies), the server log.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$MenuWaitSec = 70
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\e2e\konami-card"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$summary = Join-Path $out "summary.txt"
function Say([string]$s) { $line = "[konami-card] $s"; Write-Host $line; Add-Content $summary $line }
$checks = @()
function Check([string]$what, $pass, [string]$detail = "") {
    $script:checks += [pscustomobject]@{ what = $what; pass = [bool]$pass; detail = $detail }
    Say ("{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" }))
}
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Say "result: FAIL: a game copy is already running"; exit 1 }
$exePath = (Resolve-Path $Exe).Path

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class KcWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[KcWin]::SetProcessDPIAware() | Out-Null
function WindowShot([string]$path) {
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { return $false }
    $p.Refresh(); $h = $p.MainWindowHandle
    $r = New-Object KcWin+RECT
    if ($h -eq 0 -or -not [KcWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return $false }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [KcWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
    return $true
}
$log = Join-Path $out "game.log"
# The game log's lines with `tag`, the tag and what comes before it cut off.
function LogLines([string]$tag) {
    if (-not (Test-Path $log)) { return @() }
    $esc = [regex]::Escape($tag)
    return @(Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -match $esc } | ForEach-Object { $_ -replace "^.*$esc ", '' })
}
# Waits up to `sec` for a game log line with `tag` matching `pattern`.
function WaitLog([string]$tag, [string]$pattern, [int]$sec) {
    for ($i = 0; $i -lt $sec * 4; $i++) {
        if (LogLines $tag | Where-Object { $_ -match $pattern }) { return $true }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

# F1 open, RB until the overlay logs the Profile page (2); -Scroll: down to the scorer card.
# The Guide button until the overlay says the menu is `state` ("open" / "shut"). The overlay polls the
# pad on drawn frames only, so a short tap can fall between two polls: held 200 ms, tried again.
function MenuTo([string]$state) {
    for ($i = 0; $i -lt 4; $i++) {
        $last = @(LogLines "[overlay]" | Where-Object { $_ -match '^menu ' }) | Select-Object -Last 1
        if ($last -match "^menu $state " -or (-not $last -and $state -eq "shut")) { return $true }
        Add-Content $pad "GUIDE 200`nwait 300"
        Start-Sleep -Milliseconds 2500
    }
    return $false
}
function OpenProfile([switch]$Scroll) {
    if (-not (MenuTo "open")) { Say "the F1 menu did not open" }
    Start-Sleep -Seconds 1
    for ($i = 0; $i -lt 8; $i++) {
        $page = @(LogLines "[overlay]" | Where-Object { $_ -match '^page ' }) | Select-Object -Last 1
        if ($page -eq "page 2") { break }
        Add-Content $pad "RB`nwait 300"
        Start-Sleep -Milliseconds 1500
    }
    # The first time, D-pad down to the scorer card. Not again: the page keeps its place, and more
    # downs reach the Resume button, which Y (ImGui's input key too) would press.
    if ($Scroll) { Add-Content $pad "wait 1000`nDOWN`nwait 400`nDOWN`nwait 400`nDOWN`nwait 1500" }
    Start-Sleep -Seconds 5
}

$started = @()
$api = "http://127.0.0.1:8470"
$pad = Join-Path $out "pad.txt"
$ini = $null
try {
    # 1. Match server with Player1 (signed in: the server keeps the unlock).
    $srv = Join-Path $out "server"; New-Item -ItemType Directory -Force $srv | Out-Null
    $started += Start-Process -FilePath py -PassThru -WindowStyle Hidden -ArgumentList @(
        "-B", "`"$repo\online\matchserver\matchserver.py`"", "--db", "`"$srv\matchserver.db`"", "--host", "127.0.0.1",
        "--server-key", "konami-test-key", "--no-discord-bot") `
        -RedirectStandardError (Join-Path $srv "matchserver.log") -RedirectStandardOutput (Join-Path $srv "matchserver.out")
    for ($i = 0; $i -lt 50; $i++) { try { Invoke-RestMethod "$api/api/modes" -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 } }
    $account = @{ username = "Player1"; password = "konami-test" } | ConvertTo-Json
    Invoke-RestMethod "$api/api/register" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account | Out-Null
    $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account).token
    if (-not $token) { throw "no login token from the match server" }
    $auth = @{ Authorization = "Bearer $token" }
    $before = Invoke-RestMethod "$api/api/card-backgrounds" -Headers $auth -TimeoutSec 5
    Check "the server hides the secret before the code" (-not ($before.backgrounds.id -contains "piracy_screen")) "$($before.backgrounds.Count) listed"

    # 2. The game: windowed, the default background, signed in, scripted pad.
    $ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
    $keep = if (Test-Path $ini) { @(Get-Content $ini | Where-Object { $_ -notmatch '^(scorer_card_bg|scorer_card_bg_synced|display_mode|fullscreen|window_width|window_height)=' }) } else { @() }
    Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "window_width=1280", "window_height=720"))
    Set-Content $pad ""
    $env:NHL_VK_BACKEND = "1"; $env:NHL_PROFILE_NAME = "Player1"; $env:NHL_ACCOUNT_TOKEN = $token; $env:NHL_MATCH_SERVER = $api
    $env:NHL_DEV_PAD = $pad; $env:NHL_INPUT_FOCUS = "0"; $env:NHL_MUTE = "1"; $env:NHL_FPS_CAP = "60"; $env:NHL_KONAMI_LOG = "1"
    $user = Join-Path $out "user"; New-Item -ItemType Directory -Force $user | Out-Null
    $profileSeed = Join-Path $repo "out\online-local\p1\user"
    if (Test-Path $profileSeed) { Copy-Item -Recurse "$profileSeed\*" $user }  # past the first-run prompts
    $startGame = {
        Set-Content $pad ""
        $script:game = Start-Process -FilePath $exePath -WorkingDirectory $out -PassThru -ArgumentList @(
            "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--log_file", "`"$log`"")
        $script:started += $script:game
        Say "game pid $($script:game.Id); waiting $MenuWaitSec s for the menus"
        Start-Sleep -Seconds $MenuWaitSec
        if ($script:game.HasExited) { throw "the game exited before the menus" }
    }
    & $startGame

    # 3. F1 > Profile (RB twice), down to the scorer card, Y through all of them (and round again).
    OpenProfile -Scroll
    Add-Content $pad ((1..56 | ForEach-Object { "Y`nwait 300" }) -join "`n")  # 53 listed, and round
    Start-Sleep -Seconds 24
    WindowShot (Join-Path $out "1_hidden.png") | Out-Null
    $seen = @(LogLines "[scorer-card]" | Where-Object { $_ -match '^showing ' } | ForEach-Object { ($_ -split ' ')[1] } | Sort-Object -Unique)
    Check "the picker went through every listed card" ($seen.Count -ge 53) "$($seen.Count): $($seen -join ',')"
    Check "the picker never showed the secret before the code" (-not ($seen -contains "piracy_screen"))

    # 4. F1 shut; the code in the game's menus (UP, then the code: the extra UP must not break it).
    if (-not (MenuTo "shut")) { Say "the F1 menu did not shut" }
    Start-Sleep -Seconds 1
    $code = @("UP", "UP", "UP", "DOWN", "DOWN", "LEFT", "RIGHT", "LEFT", "RIGHT", "B", "A")
    Add-Content $pad (($code | ForEach-Object { "$_`nwait 350" }) -join "`n")
    $entered = WaitLog "[konami]" '^code entered' 15
    Check "the game took the code in the menus" $entered
    $unlocked = WaitLog "[scorer-card]" '^secret UUDDLRLRBA: unlocked piracy_screen' 10
    Check "the server unlocked it" $unlocked ((LogLines "[scorer-card]" | Where-Object { $_ -match '^secret ' }) -join ' | ')
    Start-Sleep -Milliseconds 1200
    WindowShot (Join-Path $out "2_reveal.png") | Out-Null
    Start-Sleep -Milliseconds 2000
    WindowShot (Join-Path $out "3_reveal.png") | Out-Null
    Check "the reveal card showed" (@(LogLines "[konami]" | Where-Object { $_ -eq "reveal piracy_screen" }).Count -eq 1)
    $after = Invoke-RestMethod "$api/api/card-backgrounds" -Headers $auth -TimeoutSec 5
    $row = $after.backgrounds | Where-Object { $_.id -eq "piracy_screen" }
    Check "the server lists it unlocked" ($row -and $row.unlocked) "$($after.backgrounds.Count) listed"
    Start-Sleep -Seconds 5  # the reveal fades

    Check "the first copy stayed up" (-not $game.HasExited)

    # 5. The game again (the unlock is the server's: it must outlive the copy that found it), F1 >
    # Profile, the scorer card: Y until the secret shows, X equips it. A fresh copy, not the F1 menu
    # opened twice: reopened, ImGui's focus sits on the tab bar and Y (its input key too) presses a tab.
    Stop-Process -Id $game.Id -Force
    Start-Sleep -Seconds 3
    $log = Join-Path $out "game2.log"
    & $startGame
    OpenProfile -Scroll
    # The card on view is the picker's latest "showing" line: one Y at a time, then read it.
    $onView = { @(LogLines "[scorer-card]" | Where-Object { $_ -match '^showing ' }) | Select-Object -Last 1 }
    $listed = $false
    for ($i = 0; $i -lt 56 -and -not $listed; $i++) {
        Add-Content $pad "Y`nwait 300"
        Start-Sleep -Milliseconds 1500
        $listed = (& $onView) -match '^showing piracy_screen unlocked'
    }
    Check "the picker lists it after the code" $listed
    Start-Sleep -Milliseconds 1500
    Check "the picker stays on it" ((& $onView) -match '^showing piracy_screen unlocked') "$(& $onView)"
    WindowShot (Join-Path $out "4_listed.png") | Out-Null
    Add-Content $pad "X"
    $equipped = WaitLog "[scorer-card]" '^server equip piracy_screen: ok' 10
    Check "the server took the equip" $equipped
    Start-Sleep -Seconds 2
    WindowShot (Join-Path $out "5_equipped.png") | Out-Null
    $player = Invoke-RestMethod "$api/api/players/Player1" -TimeoutSec 5
    Check "Player1's profile names it" ($player.card_bg -eq "piracy_screen") "card_bg=$($player.card_bg)"
    Check "the second copy stayed up" (-not $game.HasExited)
} catch {
    Check "no error" $false "$_"
} finally {
    foreach ($p in $started) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    foreach ($k in "NHL_PROFILE_NAME", "NHL_ACCOUNT_TOKEN", "NHL_MATCH_SERVER", "NHL_DEV_PAD", "NHL_KONAMI_LOG") { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
}
foreach ($l in LogLines "[konami]") { Add-Content $summary "  log [konami] $l" }
$failed = @($checks | Where-Object { -not $_.pass })
if ($failed.Count -or -not $checks.Count) { Say "result: FAIL: $(($failed | ForEach-Object { $_.what }) -join '; ')"; exit 1 }
Say "result: PASS"
