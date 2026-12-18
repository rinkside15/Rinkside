# PlayStation button icons (shared/input/ps_buttons.cpp): boots a build three times on one user folder, first
# with NHL_BUTTON_ICONS=playstation (as with a PlayStation controller connected), then with
# NHL_BUTTON_ICONS=xbox, then without it (the controllers Windows lists decide; the answer is logged). Each launch goes to the first menu (A at the language picker, START from
# the legal screen on), screenshots it, then presses BACK (the menus' Help popup, which shows most
# of the button icons) and screenshots that. The PlayStation launch must log a redrawn icon for
# the face buttons and serve no icon it could not redraw; the Xbox launch must redraw none; the automatic launch must have looked for the controller.
#
#   powershell -File scripts\e2e\ps_button_icons.ps1 -GameRoot <game> -Dir <run dir>
#     -Exe <path>   build to test (default: the dev build)
#     -Lock <file>  game window lock, created exclusively, deleted at the end ("" = none)
#
# Writes <Dir>\<ps|xbox>.log, <ps|xbox>-menu.png / -help.png, the redrawn icon files (ps-icons\,
# NHL_PS_BUTTONS_DUMP) and ps-icons.png (each beside the game's own); exits 1 when a check fails.
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$Dir,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$TimeoutSec = 150
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$exePath = if ([IO.Path]::IsPathRooted($Exe)) { $Exe } else { Join-Path $repo $Exe }
if (-not (Test-Path $exePath)) { throw "build not found: $exePath" }
New-Item -ItemType Directory -Force $Dir | Out-Null
$cache = Join-Path $Dir "cache"; $user = Join-Path $Dir "user"
Remove-Item -Recurse -Force $cache, $user -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $cache, $user | Out-Null
function Boot([string]$tag, [string]$icons) {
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
    $env:NHL_BUTTON_ICONS = $icons
    $env:NHL_PS_BUTTONS_DUMP = Join-Path $Dir "$tag-icons"
    Remove-Item -Recurse -Force $env:NHL_PS_BUTTONS_DUMP -ErrorAction SilentlyContinue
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
            if (-not $picker -and $new.Contains("languageselect.big")) { $picker = $true; & $send @("wait 3000", "A") }
            if ($new.Contains("[db-open] db\nhlng.db")) { $legal = $true }
            if ($new -match "draws/frame=(8[5-9]|9\d|\d{3,})") { $menu = $true; break }
        }
        if ($menu) {
            Start-Sleep -Seconds 4; & $send @("shot $tag-menu"); Start-Sleep -Seconds 2
            & $send @("BACK", "wait 2500", "shot $tag-help"); Start-Sleep -Seconds 4
        }
    } finally {
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit(10000) | Out-Null }
        Remove-Item Env:NHL_BUTTON_ICONS, Env:NHL_PS_BUTTONS_DUMP -ErrorAction SilentlyContinue
    }
    $text = Get-Content $log -Raw
    $redrawn = @([regex]::Matches($text, "\[ps-buttons\] (\w+): PlayStation icon") | ForEach-Object { $_.Groups[1].Value })
    $kept = @([regex]::Matches($text, "\[ps-buttons\] (\w+): (no lettering found, )?kept") | ForEach-Object { $_.Groups[1].Value })
    $answer = ([regex]::Match($text, "\[ps-buttons\] [^\r\n]*(PlayStation button icons|no PlayStation controller[^\r\n]*)")).Value
    Write-Host "[ps-buttons] $tag menu=$menu redrawn=$($redrawn -join ',') kept=$($kept -join ',') $answer"
    return @{ menu = $menu; redrawn = $redrawn; kept = $kept; asked = [bool]$answer; answer = $answer }
}
if ($Lock) {
    $end = (Get-Date).AddMinutes(30)
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch { if ((Get-Date) -gt $end) { throw "lock $Lock held for 30 min" }; Start-Sleep -Seconds 15 }
    }
}
try {
    $ps = Boot "ps" "playstation"
    $xbox = Boot "xbox" "xbox"
    $auto = Boot "auto" ""
} finally {
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
}
# Each redrawn icon beside the game's own (tools/content/ps_button_art.py --compare).
if (Test-Path (Join-Path $Dir "ps-icons")) {
    py (Join-Path $repo "tools\content\ps_button_art.py") --compare (Join-Path $Dir "ps-icons") --game $GameRoot --out (Join-Path $Dir "ps-icons.png")
}
$checks = @(
    @("PlayStation launch reached the menu", $ps.menu),
    @("PlayStation launch redrew the A button (cross)", ($ps.redrawn -contains "a")),
    @("PlayStation launch kept no icon it meant to redraw", ($ps.kept.Count -eq 0), ($ps.kept -join ",")),
    @("Xbox launch reached the menu", $xbox.menu),
    @("Xbox launch redrew no icon", ($xbox.redrawn.Count -eq 0), ($xbox.redrawn -join ",")),
    @("automatic launch looked for a PlayStation controller", $auto.asked, $auto.answer)
)
$ok = $true
foreach ($c in $checks) {
    $pass = [bool]$c[1]; if (-not $pass) { $ok = $false }
    Write-Host ("{0} {1}{2}" -f $(if ($pass) { "PASS" } else { "FAIL" }), $c[0], $(if ($c.Count -gt 2 -and $c[2]) { ": " + $c[2] } else { "" }))
}
Write-Host ("[ps-buttons] {0} (screens in {1})" -f $(if ($ok) { "PASS" } else { "FAIL" }), $Dir)
exit $(if ($ok) { 0 } else { 1 })
