# Scorer card picker (F1 menu > Profile), end to end: a fresh local match server with a signed-in
# test account (no Blaze needed), the game at the main menu, the scripted pad opening the F1 menu,
# paging to Profile, browsing the scorer card backgrounds and equipping one.
# The match server decides what's unlocked (/api/card-backgrounds). Without Blaze it can't read the
# career EASHL line, so the challenge backgrounds are locked; Player1 is granted Tournament Champion
# in its database (scorer_cards, what the admin grant-card writes), so that one is unlocked.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\scorer_card_picker_test.ps1 -GameRoot <game> [-Exe <build>]
#   -Nav "<pad lines>"  the pad route on the Profile tab after Frozen Pond, ;-separated (default:
#                       five Y to Tournament Champion, the last of seven; X equips it)
#
# Output: out\e2e\scorer-card-picker\ summary.txt ("result: PASS" / "result: FAIL: ..."),
# 1_profile.png (Classic, equipped), 2_locked.png (Frozen Pond: its challenge), 3_next.png
# (Tournament Champion, Equip), 4_equipped.png, the game log.
# PASS: the picker showed "classic unlocked equipped", "frozen_pond locked" and "tournament_champion
# unlocked", the server took the equip ("server equip tournament_champion: ok"), the settings file's copy
# holds scorer_card_bg=tournament_champion and Player1's profile on the server names it.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Nav = "Y;wait 600;Y;wait 600;Y;wait 600;Y;wait 600;Y;wait 1500;X",
    [int]$MenuWaitSec = 70
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$out = Join-Path $repo "out\e2e\scorer-card-picker"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $out | Out-Null
$summary = Join-Path $out "summary.txt"
function Say([string]$s) { $line = "[scorer-card-picker] $s"; Write-Host $line; Add-Content $summary $line }
if (Get-Process nhllegacy -ErrorAction SilentlyContinue) { Say "result: FAIL: a game copy is already running"; exit 1 }
$exePath = (Resolve-Path $Exe).Path

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class PkWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[PkWin]::SetProcessDPIAware() | Out-Null
function WindowShot([string]$path) {
    $p = Get-Process nhllegacy -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $p) { return $false }
    $p.Refresh(); $h = $p.MainWindowHandle
    $r = New-Object PkWin+RECT
    if ($h -eq 0 -or -not [PkWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return $false }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [PkWin]::PrintWindow($h, $dc, 3) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
    return $true
}

$started = @()
$playerInfo = $null
try {
    # 1. Match server with Player1 (the F1 Profile tab needs a signed-in account).
    $srv = Join-Path $out "server"; New-Item -ItemType Directory -Force $srv | Out-Null
    $started += Start-Process -FilePath python -PassThru -WindowStyle Hidden -ArgumentList @(
        "-B", "`"$repo\online\matchserver\matchserver.py`"", "--db", "`"$srv\matchserver.db`"", "--host", "127.0.0.1",
        "--server-key", "picker-test-key", "--no-discord-bot") `
        -RedirectStandardError (Join-Path $srv "matchserver.log") -RedirectStandardOutput (Join-Path $srv "matchserver.out")
    $api = "http://127.0.0.1:8470"
    for ($i = 0; $i -lt 50; $i++) { try { Invoke-RestMethod "$api/api/modes" -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 200 } }
    $account = @{ username = "Player1"; password = "picker-test" } | ConvertTo-Json
    Invoke-RestMethod "$api/api/register" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account | Out-Null
    $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -TimeoutSec 5 -Body $account).token
    if (-not $token) { throw "no login token from the match server" }
    $grant = Join-Path $srv "grant.py"
    Set-Content -Path $grant -Encoding ascii -Value @(
        "import sqlite3, sys",
        "c = sqlite3.connect(sys.argv[1])",
        "c.execute(""INSERT INTO scorer_cards (user_id, card, granted) SELECT id, 'tournament_champion', 0 FROM users WHERE username = 'Player1'"")",
        "c.commit()")
    & py -I $grant (Join-Path $srv "matchserver.db")

    # 2. The game: light window, the default background, signed in, scripted pad.
    $ini = Join-Path (Split-Path $exePath) "nhl_enhancements.ini"
    $keep = if (Test-Path $ini) { @(Get-Content $ini | Where-Object { $_ -notmatch '^(scorer_card_bg|scorer_card_bg_synced|display_mode|fullscreen|window_width|window_height)=' }) } else { @() }
    Set-Content $ini -Encoding ascii -Value ($keep + @("display_mode=0", "fullscreen=0", "window_width=1280", "window_height=720"))
    $pad = Join-Path $out "pad.txt"; Set-Content $pad ""
    $log = Join-Path $out "game.log"
    $env:NHL_VK_BACKEND = "1"; $env:NHL_PROFILE_NAME = "Player1"; $env:NHL_ACCOUNT_TOKEN = $token; $env:NHL_MATCH_SERVER = $api
    $env:NHL_DEV_PAD = $pad; $env:NHL_INPUT_FOCUS = "0"; $env:NHL_MUTE = "1"; $env:NHL_FPS_CAP = "60"
    $user = Join-Path $out "user"; New-Item -ItemType Directory -Force $user | Out-Null
    $profileSeed = Join-Path $repo "out\online-local\p1\user"
    if (Test-Path $profileSeed) { Copy-Item -Recurse "$profileSeed\*" $user }  # past the first-run prompts
    $game = Start-Process -FilePath $exePath -WorkingDirectory $out -PassThru -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"", "--log_file", "`"$log`"")
    $started += $game
    Say "game pid $($game.Id); waiting $MenuWaitSec s for the menus"
    Start-Sleep -Seconds $MenuWaitSec
    if ($game.HasExited) { throw "the game exited before the menus" }

    # 3. F1 menu (Guide), RB twice to Profile, D-pad down to the scorer card.
    Add-Content $pad "GUIDE`nwait 1500`nRB`nwait 600`nRB`nwait 2000`nDOWN`nwait 400`nDOWN`nwait 400`nDOWN`nwait 1500"   # D-pad down to the scorer card (the page scrolls to it)
    Start-Sleep -Seconds 6
    WindowShot (Join-Path $out "1_profile.png") | Out-Null
    # 4. Y: Frozen Pond, locked by the server (no EASHL line without Blaze).
    Add-Content $pad "Y"
    Start-Sleep -Seconds 3
    WindowShot (Join-Path $out "2_locked.png") | Out-Null
    # 5. The route to Tournament Champion and its Equip.
    $steps = $Nav -split ";"
    $half = [Math]::Max(1, $steps.Count - 1)
    Add-Content $pad (($steps[0..($half - 1)]) -join "`n")
    Start-Sleep -Seconds 6
    WindowShot (Join-Path $out "3_next.png") | Out-Null
    if ($half -lt $steps.Count) { Add-Content $pad (($steps[$half..($steps.Count - 1)]) -join "`n") }
    Start-Sleep -Seconds 4
    WindowShot (Join-Path $out "4_equipped.png") | Out-Null
    $playerInfo = Invoke-RestMethod "$api/api/players/Player1" -TimeoutSec 5
} catch {
    Say "error: $_"
} finally {
    foreach ($p in $started) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    foreach ($k in "NHL_PROFILE_NAME", "NHL_ACCOUNT_TOKEN", "NHL_MATCH_SERVER", "NHL_DEV_PAD") { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
}

$lines = if (Test-Path $log) { @(Select-String -Path $log -Pattern "\[scorer-card\] " | ForEach-Object { $_.Line -replace '^.*\[scorer-card\] ', '' }) } else { @() }
foreach ($l in $lines) { Say "log: $l" }
$saved = (Get-Content $ini -ErrorAction SilentlyContinue | Where-Object { $_ -match '^scorer_card_bg=' }) -replace '^scorer_card_bg=', ''
Say "settings: scorer_card_bg=$saved"
$fail = $null
if (-not ($lines -contains "showing classic unlocked equipped")) { $fail = "the picker never showed Classic as equipped" }
elseif (-not ($lines -contains "showing frozen_pond locked")) { $fail = "Frozen Pond (25 games; the server has no line) did not show as locked" }
elseif (-not ($lines -contains "showing tournament_champion unlocked")) { $fail = "the granted Tournament Champion never showed unlocked" }
elseif (-not ($lines -contains "server equip tournament_champion: ok")) { $fail = "the server did not take the equip" }
elseif ($saved -ne "tournament_champion") { $fail = "the settings file holds '$saved', not tournament_champion" }
elseif ($playerInfo.card_bg -ne "tournament_champion") { $fail = "Player1's profile on the server names '$($playerInfo.card_bg)'" }
if ($fail) { Say "result: FAIL: $fail"; exit 1 }
Say "result: PASS"
