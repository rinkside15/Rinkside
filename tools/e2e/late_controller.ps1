# Late controller (tools/sdk/rexglue-sdl-player-one-slot.patch): a pad plugged in after the game
# started must be player 1, or the game signs in nobody for it and says it can't connect to
# the Xbox servers. Boots a build with no scripted pad, waits for the first menu (language
# picker), then plugs in a virtual Xbox 360 pad (ViGEmBus) and drives the boot menus with
# it alone: A at the picker, START from the legal screen on, to the main menu.
#
#   powershell -File tools\e2e\late_controller.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>      build to test (default: the dev build)
#     -ViGEmClient <dll>  Nefarius.ViGEm.Client.dll (default: DualSenseX's copy)
#
# Checks: the virtual pad is player 1 (added at index 0, or swapped there on its first press
# when an idle device held it), the game reached the main menu on its presses, and the game
# never asked about user 1's privileges. Writes <Dir>\late.log (the SDL driver's "Added at
# index" and "swapped devices" lines) and result.txt.
# Needs ViGEmBus. Real pads may stay plugged in; leave them alone during the run.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$ViGEmClient = "$env:LOCALAPPDATA\DualSenseX\app-1.4.9\Nefarius.ViGEm.Client.dll",
    [int]$TimeoutSec = 180
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$GameRoot = (Resolve-Path $GameRoot).Path
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not (Test-Path $ViGEmClient)) { throw "ViGEm client not found: $ViGEmClient" }
[void][Reflection.Assembly]::LoadFrom($ViGEmClient)
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $log = Join-Path $Dir "late.log"
Remove-Item -Recurse -Force $cache, $user, $log -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null

$env:NHL_VK_BACKEND = "1"; $env:NHL_LOG_ASSET_OPENS = "1"; $env:NHL_ONLINE_TRACE = "2"
Remove-Item Env:NHL_DEV_PAD, Env:NHL_BUTTON_ICONS -ErrorAction SilentlyContinue
$client = New-Object Nefarius.ViGEm.Client.ViGEmClient
$pad = $null; $pad2 = $null
$X = [Nefarius.ViGEm.Client.Targets.Xbox360.Xbox360Button]
function Press($button, [int]$ms = 120) {
    $pad.SetButtonState($button, $true); Start-Sleep -Milliseconds $ms
    $pad.SetButtonState($button, $false); Start-Sleep -Milliseconds 80
}

$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
$deadline = (Get-Date).AddSeconds($TimeoutSec)
$picker = $false; $legal = $false; $menu = $false; $seen = 0
try {
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 300
        if ($legal) { Press $X::Start }
        if (-not (Test-Path $log)) { continue }
        $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
        try { $f.Position = $seen; $new = (New-Object IO.StreamReader($f)).ReadToEnd(); $seen = $f.Length }
        finally { $f.Close() }
        if (-not $picker -and $new.Contains("languageselect.big")) {
            $picker = $true
            # The game is up and waiting: the controller is plugged in only now.
            $pad = $client.CreateXbox360Controller()
            $pad.Connect()
            Write-Host "[late] virtual Xbox 360 pad plugged in"
            Start-Sleep -Seconds 3
            Press $X::A
        }
        if ($new.Contains("[db-open] db\nhlng.db")) { $legal = $true }
        if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
    }
    if ($menu) {
        # Local play: player 1 has pressed, so a second pad plugged in and pressed now stays
        # out of player 1.
        $pad2 = $client.CreateXbox360Controller()
        $pad2.Connect()
        Start-Sleep -Seconds 3
        $pad2.SetButtonState($X::B, $true); Start-Sleep -Milliseconds 120; $pad2.SetButtonState($X::B, $false)
        Start-Sleep -Seconds 2
    }
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    if ($pad) { try { $pad.Disconnect() } catch {} }
    if ($pad2) { try { $pad2.Disconnect() } catch {} }
    $client.Dispose()
    Remove-Item Env:NHL_ONLINE_TRACE, Env:NHL_LOG_ASSET_OPENS -ErrorAction SilentlyContinue
}

$text = Get-Content $log -Raw
# The SDL driver's own lines: each add (name, then its slot) and each swap.
$adds = [regex]::Matches($text, 'OnControllerDeviceAdded: "([^"]*)"[^\r\n]*[\r\n]+[^\r\n]*Added at index (\d)')
$virtual = @($adds | Where-Object { $_.Groups[1].Value -match "Xbox 360" })
$slot = if ($virtual.Count) { [int]$virtual[0].Groups[2].Value } else { -1 }
$slot2 = if ($virtual.Count -gt 1) { [int]$virtual[1].Groups[2].Value } else { -1 }
# Swaps logged while only the first virtual pad was in (before the second one's add).
$cut = if ($virtual.Count -gt 1) { $virtual[1].Index } else { $text.Length }
$swaps = @([regex]::Matches($text.Substring(0, $cut), "player 1 and player (\d) swapped devices") | ForEach-Object { [int]$_.Groups[1].Value - 1 })
$later = [regex]::Matches($text.Substring($cut), "swapped devices").Count
if ($slot -gt 0 -and $swaps -contains $slot) { $slot = 0 }
$user1 = [regex]::Matches($text, "XamUserCheckPrivilege\(user 1,").Count
$lines = @()
$lines += "devices added: " + (($adds | ForEach-Object { "$($_.Groups[1].Value)->$($_.Groups[2].Value)" }) -join ", ")
$checks = @(
    @("the virtual pad was plugged in after the game started", $picker),
    @("the virtual pad is player 1", ($slot -eq 0), "slot $slot"),
    @("its presses reached the main menu", $menu),
    @("a second pad pressed after that does not take player 1", ($slot2 -gt 0 -and $later -eq 0), "slot $slot2, $later swap(s)"),
    @("the game never asked about user 1", ($user1 -eq 0), "$user1 call(s)")
)
$ok = $true
foreach ($c in $checks) {
    $pass = [bool]$c[1]; if (-not $pass) { $ok = $false }
    $lines += ("{0} {1}{2}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $c[0], $(if ($c.Count -gt 2 -and $c[2]) { ": " + $c[2] } else { "" }))
}
$lines += $(if ($ok) { "PASS" } else { "FAIL" })
$lines | Set-Content (Join-Path $Dir "result.txt")
$lines | ForEach-Object { Write-Host "[late] $_" }
exit $(if ($ok) { 0 } else { 1 })
