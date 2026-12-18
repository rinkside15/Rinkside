# E2E: controller -> keyboard -> controller in the menus (shared/input/menu_kbm.h). Report: after using the
# keyboard in the menus, going back to the controller leaves some of its buttons dead.
# Boots a light copy of a build with NO scripted pad and a virtual Xbox 360 pad (ViGEmBus), drives
# the boot screens with the pad, then on the main menu:
#   1. pad: every menu button once (d-pad, LB/RB, X, Y, BACK)
#   2. keyboard and mouse (real SendInput events, the window in front): arrows, WASD, Q/E, X/Y,
#      Backspace, mouse wheel, and the chords people hit by accident (Alt+key, Shift+key)
#   3. pad: the same buttons again
# Checks, from what the guest's pad read returns (NHL_MENU_PROBE "poll XXXX"): each pad press in
# step 3 reaches the game as exactly that button and lets go after it; the keyboard's buttons are
# back to 0000 after step 2 ([menu-kbm] keys/mouse now); the game keeps running.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\menu_pad_kbm_switch.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>         build to test (default: the dev build)
#     -ViGEmClient <dll>  Nefarius.ViGEm.Client.dll (default: DualSenseX's copy)
# The window takes the foreground for about two minutes: hands off the keyboard and mouse.
# Writes <Dir>\result.txt, game.log, menu_probe.txt and NN_<step>.png.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$ViGEmClient = "$env:LOCALAPPDATA\DualSenseX\app-1.4.9\Nefarius.ViGEm.Client.dll",
    [int]$TimeoutSec = 200
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
$GameRoot = (Resolve-Path $GameRoot).Path
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
if (-not (Test-Path $ViGEmClient)) { throw "ViGEm client not found: $ViGEmClient" }
[void][Reflection.Assembly]::LoadFrom($ViGEmClient)
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $log = Join-Path $Dir "game.log"
$probe = Join-Path $Dir "menu_probe.txt"
Remove-Item -Recurse -Force $cache, $user, $log, $probe -ErrorAction SilentlyContinue
Get-ChildItem $Dir -Filter *.png -ErrorAction SilentlyContinue | Remove-Item
New-Item -ItemType Directory -Force $cache, $user | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public class SwW {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, int data, UIntPtr extra);
}
'@
$results = @()
function Step([string]$name, [bool]$ok, [string]$detail = "") {
    $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name$(if ($detail) { ": $detail" })"
    Write-Host "[switch] $($script:results[-1])"
}
function ReadText([string]$path) {
    if (-not (Test-Path $path)) { return "" }
    $f = [IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}

# Light test copy: small window, 1x internal resolution, below-normal priority.
$env:NHL_VK_BACKEND = "1"; $env:NHL_VK_WINDOW = "640x360"; $env:NHL_VK_SS = "1"
$env:NHL_MENU_KBM_LOG = "1"; $env:NHL_MENU_PROBE = $probe; $env:NHL_LOG_ASSET_OPENS = "1"
Remove-Item Env:NHL_DEV_PAD, Env:NHL_INPUT_FOCUS -ErrorAction SilentlyContinue
$client = New-Object Nefarius.ViGEm.Client.ViGEmClient
$pad = $client.CreateXbox360Controller()
$pad.Connect()
$X = [Nefarius.ViGEm.Client.Targets.Xbox360.Xbox360Button]
$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
try { $p.PriorityClass = 'BelowNormal' } catch {}

function Hwnd { $p.Refresh(); return $p.MainWindowHandle }
function Front { [SwW]::SetForegroundWindow((Hwnd)) | Out-Null; Start-Sleep -Milliseconds 250 }
$shot = 0
function Snap([string]$name) {
    $h = Hwnd; $r = New-Object SwW+RECT; [SwW]::GetWindowRect($h, [ref]$r) | Out-Null
    $w = $r.R - $r.L; $hh = $r.B - $r.T
    if ($w -lt 200) { return $null }
    $bmp = New-Object System.Drawing.Bitmap($w, $hh)
    $g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc(); [SwW]::PrintWindow($h, $dc, 2) | Out-Null; $g.ReleaseHdc($dc); $g.Dispose()
    $script:shot++; $file = Join-Path $Dir ("{0:00}_{1}.png" -f $script:shot, $name); $bmp.Save($file); $bmp.Dispose()
    return $file
}
function Press($button, [int]$ms = 150) {
    $pad.SetButtonState($button, $true); Start-Sleep -Milliseconds $ms
    $pad.SetButtonState($button, $false); Start-Sleep -Milliseconds 450
}
function KeyDown([byte]$vk) { [SwW]::keybd_event($vk, [byte][SwW]::MapVirtualKey($vk, 0), 0, [UIntPtr]::Zero) }
function KeyUp([byte]$vk) { [SwW]::keybd_event($vk, [byte][SwW]::MapVirtualKey($vk, 0), 2, [UIntPtr]::Zero) }
function Key([byte]$vk, [int]$holdMs = 150) { Front; KeyDown $vk; Start-Sleep -Milliseconds $holdMs; KeyUp $vk; Start-Sleep -Milliseconds 450 }
# A key pressed alone, a modifier then pressed, the key let go first (its release then comes as
# WM_SYSKEYUP under Alt), the modifier let go last.
function KeyThenMod([byte]$vk, [byte]$mod) {
    Front; KeyDown $vk; Start-Sleep -Milliseconds 120; KeyDown $mod; Start-Sleep -Milliseconds 120
    KeyUp $vk; Start-Sleep -Milliseconds 120; KeyUp $mod; Start-Sleep -Milliseconds 450
}
function Wheel([int]$notches) {
    Front; $h = Hwnd; $r = New-Object SwW+RECT; [SwW]::GetClientRect($h, [ref]$r) | Out-Null
    $pt = New-Object SwW+POINT; $pt.X = [int]($r.R / 2); $pt.Y = [int]($r.B / 2); [SwW]::ClientToScreen($h, [ref]$pt) | Out-Null
    [SwW]::SetCursorPos($pt.X, $pt.Y) | Out-Null; Start-Sleep -Milliseconds 150
    [SwW]::mouse_event(0x0800, 0, 0, 120 * $notches, [UIntPtr]::Zero); Start-Sleep -Milliseconds 700
}
# The guest's pad-0 reads since probe offset $from: "poll XXXX" values, in order.
function Polls([int]$from) {
    $t = ReadText $probe
    if ($t.Length -le $from) { return @() }
    return @([regex]::Matches($t.Substring($from), ' poll ([0-9a-f]{4})') | ForEach-Object { [Convert]::ToInt32($_.Groups[1].Value, 16) })
}
# Presses a pad button and returns what the guest saw: did it get the bit, only that bit, let go.
function PadCheck([string]$name, $button, [int]$bit) {
    Start-Sleep -Milliseconds 300
    $from = (ReadText $probe).Length
    Press $button 150
    Start-Sleep -Milliseconds 400
    $seen = Polls $from
    $got = @($seen | Where-Object { $_ -band $bit }).Count -gt 0
    $extra = @($seen | Where-Object { $_ -band (-bnot $bit) -band 0xFFFF }).Count -gt 0
    $last = if ($seen.Count) { $seen[-1] } else { -1 }
    $detail = "polls " + (($seen | ForEach-Object { '{0:x4}' -f $_ }) -join ',')
    return [pscustomobject]@{ Name = $name; Got = $got; Extra = $extra; Released = ($last -eq 0); Detail = $detail }
}
$buttons = @(
    @("d-pad down", $X::Down, 0x0002), @("d-pad up", $X::Up, 0x0001),
    @("d-pad right", $X::Right, 0x0008), @("d-pad left", $X::Left, 0x0004),
    @("LB", $X::LeftShoulder, 0x0100), @("RB", $X::RightShoulder, 0x0200),
    @("X", $X::X, 0x4000), @("Y", $X::Y, 0x8000), @("BACK", $X::Back, 0x0020)
)

$deadline = (Get-Date).AddSeconds($TimeoutSec)
$menu = $false
try {
    # Boot screens on the pad alone: A on the language picker, START/A until the main menu draws.
    while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 700
        $t = ReadText $log
        if ($t -match "draws/frame=(8[5-9]|9\d|\d{3,})" -and $t -match "\[menu-kbm\] PRESS START left") { $menu = $true; break }
        if ($t.Contains("languageselect.big")) { Press $X::A; Press $X::Start }
    }
    Step "the pad alone reached the main menu" $menu
    if (-not $menu) { throw "no main menu" }
    # First-run screens (gamer type, controls, team...) take A; give them a few, then settle.
    for ($i = 0; $i -lt 6; $i++) { Press $X::A; Start-Sleep 2 }
    Start-Sleep 3
    Snap "menu" | Out-Null

    # 1. Pad first.
    $before = @(); foreach ($b in $buttons) { $before += PadCheck $b[0] $b[1] $b[2] }
    $ok1 = @($before | Where-Object { -not $_.Got -or $_.Extra -or -not $_.Released }).Count -eq 0
    Step "step 1: every pad button reaches the game alone and lets go" $ok1 (($before | Where-Object { -not $_.Got -or $_.Extra -or -not $_.Released } | ForEach-Object { "$($_.Name) [$($_.Detail)]" }) -join '; ')
    Snap "after-pad-1" | Out-Null

    # 2. Keyboard and mouse.
    $kbFrom = (ReadText $log).Length
    foreach ($vk in 0x28, 0x26, 0x27, 0x25, 0x53, 0x57, 0x44, 0x41, 0x51, 0x45, 0x58, 0x59, 0x08) { Key $vk }
    Wheel -1; Wheel 1
    KeyThenMod 0x28 0x12    # Down, then Alt, Down let go under Alt
    KeyThenMod 0x26 0x10    # Up, then Shift
    KeyThenMod 0x51 0x11    # Q, then Ctrl
    Start-Sleep 1
    Snap "after-keyboard" | Out-Null
    $kb = (ReadText $log).Substring($kbFrom)
    $states = @([regex]::Matches($kb, '\[menu-kbm\] keys/mouse now ([0-9A-F]{4})') | ForEach-Object { $_.Groups[1].Value })
    Step "step 2: the keyboard reached the game" ($kb -match '\[menu-kbm\] controller 1 gets buttons=0002')
    $lastKb = if ($states.Count) { $states[-1] } else { "none" }
    Step "step 2: no key is still held after the keys were let go" ($lastKb -eq "0000") "last keys/mouse state $lastKb"

    # 3. Back to the pad.
    $after = @(); foreach ($b in $buttons) { $after += PadCheck $b[0] $b[1] $b[2] }
    foreach ($r in $after) {
        Step "step 3: pad $($r.Name) reaches the game alone and lets go" ($r.Got -and -not $r.Extra -and $r.Released) $r.Detail
    }
    Snap "after-pad-2" | Out-Null
    Step "no fatal" ((ReadText $log) -notmatch "\[FATAL\]")
    Step "the game is still running" (-not $p.HasExited)
} catch {
    Step "rig ran to the end" $false $_.Exception.Message
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    try { $pad.Disconnect() } catch {}
    $client.Dispose()
    Remove-Item Env:NHL_MENU_KBM_LOG, Env:NHL_MENU_PROBE, Env:NHL_LOG_ASSET_OPENS, Env:NHL_VK_WINDOW, Env:NHL_VK_SS -ErrorAction SilentlyContinue
}
$results += "RESULT $(if ($results -match '^FAIL') { 'FAIL' } else { 'PASS' })"
$results | Set-Content (Join-Path $Dir "result.txt")
Write-Host "[switch] $($results[-1])"
exit $(if ($results[-1] -eq 'RESULT PASS') { 0 } else { 1 })
