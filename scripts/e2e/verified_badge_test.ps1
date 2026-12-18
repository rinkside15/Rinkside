# Verified badge end to end (online/client/lobby/lobby_pictures.h).
#
# 1. Server: a fresh match server; two accounts sign up (both online); the host CLI
#    gives one the badge (--set-verified <name> on). /api/online and /api/players must
#    say verified for that one only; after --set-verified off, for nobody.
# 2. Game: boots a fresh profile to its first menu with NHL_LOBBY_PICTURES_TEST naming a menu label as a
#    verified player and another as a plain one, and screenshots the menu: the first has
#    picture + badge before its text, the second picture only.
#
#   powershell -File scripts\e2e\verified_badge_test.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>        build to test (default: the dev build)
#     -Verified <label>  menu label drawn as a verified player (default User: the
#                        footer's right-aligned gamertag on the fresh profile's first screen)
#     -Plain <label>     menu label drawn as a plain player (default Select)
#     -SkipGame          the server half only
#
# Writes <Dir>\server.txt (the replies), <Dir>\game.log, <Dir>\verified-menu.png (the
# game's picture), <Dir>\verified-window.png (the window, overlay included: look at it)
# and <Dir>\summary.txt (PASS/FAIL per check); exits 1 when a check fails.
param(
    [string]$GameRoot = "",
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Verified = "User",
    [string]$Plain = "Select",
    [int]$Port = 18471,
    [int]$TimeoutSec = 150,
    [switch]$SkipGame
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$summary = New-Object System.Collections.Generic.List[string]
$failed = $false
function Check([string]$what, [bool]$ok) {
    $line = "{0} {1}" -f $(if ($ok) { "PASS" } else { "FAIL" }), $what
    $script:summary.Add($line); Write-Host "[verified] $line"
    if (-not $ok) { $script:failed = $true }
}

# --- 1. server -------------------------------------------------------------------
$server = Join-Path $repo "online\matchserver\matchserver.py"
$db = Join-Path $Dir "matchserver.db"
Remove-Item $db, "$db-wal", "$db-shm" -ErrorAction SilentlyContinue
$base = "http://127.0.0.1:$Port"
$srv = Start-Process -FilePath py -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $Dir "server.err") `
    -ArgumentList @("`"$server`"", "--db", "`"$db`"", "--host", "127.0.0.1", "--http-port", "$Port",
                    "--tunnel-port", "47891")
$out = New-Object System.Collections.Generic.List[string]
function Api([string]$method, [string]$path, $body = $null, [string]$token = "") {
    $h = @{}; if ($token) { $h["Authorization"] = "Bearer $token" }
    $req = @{ Method = $method; Uri = "$base$path"; Headers = $h; UseBasicParsing = $true }
    if ($null -ne $body) { $req.Body = ($body | ConvertTo-Json -Compress); $req.ContentType = "application/json" }
    $r = Invoke-RestMethod @req
    $script:out.Add("$method $path -> " + ($r | ConvertTo-Json -Compress -Depth 6))
    return $r
}
function SetVerified([string]$name, [string]$state) {
    $ErrorActionPreference = "Continue"  # a refusal prints to stderr
    $text = (& py $server --db $db --set-verified $name $state 2>&1 | ForEach-Object { "$_" }) -join " "
    $script:out.Add("--set-verified $name $state -> $text")
    return "$text"
}
function OnlineFlag($online, [string]$name) {
    $p = @($online.players | Where-Object { $_.username -eq $name })
    if ($p.Count -ne 1) { return $null }
    return [bool]$p[0].verified
}
try {
    $up = $false
    for ($i = 0; $i -lt 50 -and -not $up; $i++) {
        Start-Sleep -Milliseconds 200
        try { Invoke-WebRequest -UseBasicParsing "$base/api/status" | Out-Null; $up = $true } catch {}
    }
    if (-not $up) { throw "match server didn't start (see server.err)" }
    $vera = Api POST "/api/register" @{ username = "Vera_V"; password = "badge-test-pw-1" }
    $nora = Api POST "/api/register" @{ username = "Nora_N"; password = "badge-test-pw-2" }
    Check "CLI --set-verified on names the account" ((SetVerified "vera_v" "on") -match "Vera_V: verified on")
    Check "CLI refuses an unknown player" ((SetVerified "Nobody_X" "on") -match "no such player")
    # Both poll once (a signed-in poll marks its player online), then a read past the
    # listing's 2 s cache.
    Api GET "/api/online" $null $vera.token | Out-Null
    Api GET "/api/online" $null $nora.token | Out-Null
    Start-Sleep -Milliseconds 2200
    $online = Api GET "/api/online" $null $vera.token
    Check "/api/online: Vera_V verified" ((OnlineFlag $online "Vera_V") -eq $true)
    Check "/api/online: Nora_N not verified" ((OnlineFlag $online "Nora_N") -eq $false)
    Check "/api/players/Vera_V verified" ((Api GET "/api/players/Vera_V").verified -eq $true)
    Check "/api/players/Nora_N not verified" ((Api GET "/api/players/Nora_N").verified -eq $false)
    Check "CLI --set-verified off" ((SetVerified "Vera_V" "off") -match "Vera_V: verified off")
    Start-Sleep -Milliseconds 2200
    $online = Api GET "/api/online" $null $vera.token
    Check "/api/online: badge taken back" ((OnlineFlag $online "Vera_V") -eq $false)
} finally {
    if (-not $srv.HasExited) { Stop-Process -Id $srv.Id -Force }
    $out | Set-Content (Join-Path $Dir "server.txt")
}

# --- 2. game ---------------------------------------------------------------------
# The window with the overlay on it (the pictures and badges are the overlay's): the
# pad's "shot" has only the game's own picture.
function WindowShot($proc, [string]$path) {
    Add-Type -AssemblyName System.Drawing
    if (-not ("VbWin" -as [type])) {
        Add-Type @"
using System; using System.Runtime.InteropServices;
public static class VbWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
    }
    [VbWin]::SetProcessDPIAware() | Out-Null
    $proc.Refresh(); $h = $proc.MainWindowHandle
    $r = New-Object VbWin+RECT
    if ($h -eq 0 -or -not [VbWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
    [VbWin]::PrintWindow($h, $dc, 3) | Out-Null  # client area, full content
    $g.ReleaseHdc($dc); $g.Dispose(); $bmp.Save($path); $bmp.Dispose()
}
if (-not $SkipGame) {
    if (-not $GameRoot) { throw "-GameRoot is needed for the game half (or -SkipGame)" }
    $exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
    if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
    $cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"
    New-Item -ItemType Directory -Force $cache, $user | Out-Null
    $log = Join-Path $Dir "game.log"; $pad = Join-Path $Dir "pad.txt"
    Set-Content -Path $pad -Value ""
    Remove-Item $log, (Join-Path $Dir "verified-menu.png"), (Join-Path $Dir "verified-window.png") -ErrorAction SilentlyContinue
    $send = {
        param([string[]]$lines)
        for ($try = 1; ; $try++) {
            try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
            catch [System.IO.IOException] { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 50 }
        }
    }
    $env:NHL_VK_BACKEND = "1"; $env:NHL_DEV_PAD = $pad; $env:NHL_LOG_ASSET_OPENS = "1"
    $env:NHL_LOBBY_PICTURES_TEST = "*$Verified,$Plain"; $env:NHL_LOBBY_PICTURES_LOG = "1"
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
                $picker = $true; & $send @("wait 3000", "A")
            }
            if ($new.Contains("[db-open] db\nhlng.db")) { $legal = $true }
            if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
        }
        if ($menu) {
            Start-Sleep -Seconds 6; & $send @("shot verified-menu"); Start-Sleep -Seconds 3
            WindowShot $p (Join-Path $Dir "verified-window.png")
        }
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
        Remove-Item Env:NHL_LOBBY_PICTURES_TEST, Env:NHL_LOBBY_PICTURES_LOG -ErrorAction SilentlyContinue
    }
    Check "game reached the main menu" $menu
    Check "menu screenshots written" ((Test-Path (Join-Path $Dir "verified-menu.png")) -and
                                      (Test-Path (Join-Path $Dir "verified-window.png")))
    $drawn = Select-String -Path $log -Pattern "\[lobby-pictures\] verified badge: $Verified " -Quiet
    Check "menu drew the verified label ($Verified)" ([bool]$drawn)
}

$summary | Set-Content (Join-Path $Dir "summary.txt")
if ($failed) { exit 1 }
