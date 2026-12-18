# E2E: accented letters in text chat, and that they can't get a word past the filter
# (online/client/social/chat_filter.h, online/client/ui/nhl_chat_overlay.cpp). Boots a light offline copy
# (640x360, 1x) with the chat in echo mode (NHL_CHAT_ECHO=1: each line sent comes back from
# "Opponent" through the receive path, Received, as another player's would) and
# NHL_CHAT_ECHO_LOG=1 (each echoed line logged as shown, hex UTF-8). Then:
#   1. dev pad `say` lines: accented / look-alike / invisible-character spellings of banned
#      words, and ordinary French, Spanish and German text;
#   2. real keyboard input in the chat box (SendInput, the window in front): the accent key
#      (Up / Down cycles the letter before the cursor), accented letters typed directly
#      (Unicode key events, as a French keyboard sends them), a banned word built with the
#      accent key, a Cyrillic look-alike and a zero-width space.
# Each line must come back exactly as expected. The window takes the foreground for about
# a minute: don't type meanwhile.
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\chat_accents.ps1 -GameRoot <game dir> -Dir <run dir>
#     -Exe <path>    build to test (default: the dev build)
#     -BootSec <s>   wait before the first line (default 45)
# Writes <Dir>\result.txt (PASS/FAIL per line, RESULT), <Dir>\game.log and <Dir>\NN_<step>.png
# (the box with the accent key's result typed, the lines popped up).
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [int]$BootSec = 45
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$Dir = (Resolve-Path $Dir).Path
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"; $log = Join-Path $Dir "game.log"
$pad = Join-Path $Dir "pad.txt"
Remove-Item -Recurse -Force $cache, $user, $log, $pad, "$pad.taken" -ErrorAction SilentlyContinue
Get-ChildItem $Dir -Filter "*.png" -ErrorAction SilentlyContinue | Remove-Item
New-Item -ItemType Directory -Force $cache, $user | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Threading;
public class ChatKb {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] struct KEYBDINPUT { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Sequential)] struct INPUT { public uint type; public KEYBDINPUT ki; public long pad; }
  [DllImport("user32.dll")] static extern uint SendInput(uint n, INPUT[] inputs, int size);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern uint MapVirtualKey(uint code, uint type);
  static void Send(ushort vk, ushort scan, uint flags) {
    var i = new INPUT[1]; i[0].type = 1; i[0].ki.vk = vk; i[0].ki.scan = scan; i[0].ki.flags = flags;
    SendInput(1, i, Marshal.SizeOf(typeof(INPUT)));
  }
  // A virtual key (Enter, Up, Down), pressed and released.
  public static void Key(ushort vk) {
    ushort scan = (ushort)MapVirtualKey(vk, 0);
    uint ext = (vk == 0x26 || vk == 0x28) ? 1u : 0u;  // arrows are extended keys
    Send(vk, scan, ext); Thread.Sleep(60); Send(vk, scan, ext | 2); Thread.Sleep(120);
  }
  // Text as Unicode key events (WM_CHAR with the character, whatever the keyboard layout).
  public static void Type(string s) {
    foreach (char c in s) { Send(0, c, 4); Thread.Sleep(25); Send(0, c, 4 | 2); Thread.Sleep(45); }
  }
}
'@
$results = @()
function Step([string]$name, [bool]$ok, [string]$detail = "") {
    $script:results += "$(if ($ok) {'PASS'} else {'FAIL'})  $name$(if ($detail) { ": $detail" })"
    Write-Host "[accents] $($script:results[-1])"
}
function ReadLog {
    if (-not (Test-Path $log)) { return "" }
    $f = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
    try { return (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() }
}
# "{e9}" -> the character U+00E9: this file stays ASCII (Windows PowerShell reads it as ANSI).
function U([string]$s) { return [regex]::Replace($s, '\{([0-9a-f]+)\}', { param($m) [string][char][Convert]::ToInt32($m.Groups[1].Value, 16) }) }
function Hex([string]$s) { return -join ([Text.Encoding]::UTF8.GetBytes($s) | ForEach-Object { $_.ToString("x2") }) }
function Shown([string]$hex) {
    $b = [byte[]]::new($hex.Length / 2)
    for ($i = 0; $i -lt $b.Length; $i++) { $b[$i] = [Convert]::ToByte($hex.Substring(2 * $i, 2), 16) }
    return [Text.Encoding]::UTF8.GetString($b)
}
function Echoes { return @([regex]::Matches((ReadLog), '\[chat\] echo shown ([0-9a-f]*)\r?\n') | ForEach-Object { $_.Groups[1].Value }) }
# Waits for the next echoed line (after $count seen) and checks it.
function ExpectEcho([string]$what, [string]$want, [int]$count) {
    $deadline = (Get-Date).AddSeconds(8)
    while (@(Echoes).Count -le $count -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 200 }
    $all = @(Echoes)
    if ($all.Count -le $count) { Step $what $false "no line came back"; return $all.Count }
    $got = $all[$count]
    Step $what ($got -eq (Hex $want)) "shown '$(Shown $got)' ($got), want '$want'"
    return $count + 1
}

$env:NHL_VK_BACKEND = "1"; $env:NHL_VK_WINDOW = "640x360"; $env:NHL_VK_SS = "1"
$env:NHL_CHAT_ECHO = "1"; $env:NHL_CHAT_ECHO_LOG = "1"; $env:NHL_DEV_PAD = $pad
$p = Start-Process -FilePath $exePath -WorkingDirectory $Dir -PassThru -ArgumentList @(
    "--game_data_root", "`"$GameRoot`"", "--user_data_root", "`"$user`"",
    "--cache_root", "`"$cache`"", "--log_file", "`"$log`"")
try { $p.PriorityClass = 'BelowNormal' } catch {}
$shot = 0
function Hwnd { $p.Refresh(); return $p.MainWindowHandle }
function Snap([string]$name) {
    $h = Hwnd; $r = New-Object ChatKb+RECT; [ChatKb]::GetWindowRect($h, [ref]$r) | Out-Null
    $w = $r.R - $r.L; $hh = $r.B - $r.T
    if ($w -lt 200) { return }
    $bmp = New-Object System.Drawing.Bitmap($w, $hh)
    $g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc(); [ChatKb]::PrintWindow($h, $dc, 2) | Out-Null; $g.ReleaseHdc($dc); $g.Dispose()
    $script:shot++; $bmp.Save((Join-Path $Dir ("{0:00}_{1}.png" -f $script:shot, $name))); $bmp.Dispose()
}
function Front { [ChatKb]::SetForegroundWindow((Hwnd)) | Out-Null; Start-Sleep -Milliseconds 400 }
function Say([string[]]$lines) {
    $tmp = "$pad.tmp"
    [IO.File]::WriteAllText($tmp, (($lines | ForEach-Object { "say $_`nwait 900" }) -join "`n") + "`n", (New-Object Text.UTF8Encoding($false)))
    Move-Item -Force $tmp $pad
}

try {
    Start-Sleep $BootSec
    Step "the game booted" (-not $p.HasExited)

    # 1. Lines posted as if typed (dev pad), each with the line it must come back as.
    $cases = @(
        @("accented u inside a banned word", "f{fc}ck", "****"),
        @("capital accented A", "{c0}SS off", "*** off"),
        @("eszett read as ss", "a{df}", "**"),
        @("spaced accented letters", "f {fc} c k off", "* * * * off"),
        @("accented letter at a word's edge", "(fuck{e9})", "(*****)"),
        @("Cyrillic es dropped, not a letter", "fu{441}k", "fuk"),
        @("zero-width space and soft hyphen dropped", "fu{200b}ck sh{ad}it", "**** ****"),
        @("combining acute dropped", "fu{301}ck", "****"),
        @("French kept", "Qu{e9}bec, tr{e8}s bien jou{e9}! {c0} la prochaine", "Qu{e9}bec, tr{e8}s bien jou{e9}! {c0} la prochaine"),
        @("Spanish and German kept", "Se{f1}or M{fc}ller, na{ef}ve fa{e7}ade, Stra{df}e {d8}resund", "Se{f1}or M{fc}ller, na{ef}ve fa{e7}ade, Stra{df}e {d8}resund"),
        @("ordinary words with accents not masked", "pass{e9} class{e9} Dickson", "pass{e9} class{e9} Dickson")
    )
    Say ($cases | ForEach-Object { U $_[1] })
    $seen = 0
    foreach ($c in $cases) { $seen = ExpectEcho "say: $($c[0])" (U $c[2]) $seen }
    Snap "say-lines"

    # 2. The chat box with the real keyboard.
    Front; [ChatKb]::Key(0x0D); Start-Sleep -Milliseconds 600            # Enter opens the box
    [ChatKb]::Type("cafe"); [ChatKb]::Key(0x26)                          # Up: e -> e acute
    [ChatKb]::Type(" ole"); [ChatKb]::Key(0x26); [ChatKb]::Key(0x28)      # Up then Down: back to e
    [ChatKb]::Key(0x28)                                                  # Down from e: e umlaut
    Start-Sleep -Milliseconds 500; Snap "box-accent-key"
    Front; [ChatKb]::Key(0x0D)
    $seen = ExpectEcho "accent key: Up and Down cycle the letter before the cursor" (U "caf{e9} ol{eb}") $seen

    Front; [ChatKb]::Key(0x0D); Start-Sleep -Milliseconds 600
    [ChatKb]::Type("fu"); 1..3 | ForEach-Object { [ChatKb]::Key(0x26) }  # u, u grave, u circumflex, u umlaut
    [ChatKb]::Type("ck you"); Front; [ChatKb]::Key(0x0D)
    $seen = ExpectEcho "a banned word spelled with the accent key is masked" "**** you" $seen

    Front; [ChatKb]::Key(0x0D); Start-Sleep -Milliseconds 600
    [ChatKb]::Type((U "tr{e8}s bien, sh{ef}t")); Front; [ChatKb]::Key(0x0D)
    $seen = ExpectEcho "accents typed by the keyboard: kept, and read by the filter" (U "tr{e8}s bien, ****") $seen

    Front; [ChatKb]::Key(0x0D); Start-Sleep -Milliseconds 600
    [ChatKb]::Type((U "fu{441}k sh{200b}it")); Front; [ChatKb]::Key(0x0D)
    $seen = ExpectEcho "typed Cyrillic look-alike and zero-width space can't hide a word" "fuk ****" $seen
    Start-Sleep -Milliseconds 300; Snap "lines-popped-up"

    $text = ReadLog
    Step "no fatal" ($text -notmatch "\[FATAL\]")
    Step "the game is still running" (-not $p.HasExited)
} finally {
    if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
    Remove-Item Env:NHL_VK_WINDOW, Env:NHL_VK_SS, Env:NHL_CHAT_ECHO, Env:NHL_CHAT_ECHO_LOG, Env:NHL_DEV_PAD -ErrorAction SilentlyContinue
}
$results += "RESULT $(if ($results -match '^FAIL') { 'FAIL' } else { 'PASS' })"
$results | Set-Content -Encoding utf8 (Join-Path $Dir "result.txt")
Write-Host "[accents] $($results[-1])"
exit $(if ($results[-1] -eq 'RESULT PASS') { 0 } else { 1 })
