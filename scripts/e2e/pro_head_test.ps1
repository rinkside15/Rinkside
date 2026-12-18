# EASHL pro photo E2E: Player1 saves its pro in Edit Pro, which makes the game capture a
# new pro photo (a whole-frame resolve that the CPU linearizes, crops and PNG-encodes into the
# PROFILE save, shared/media/composite_readback.cpp). The rig then pulls the PNGs out of the save and
# checks the 256x256 head: a broken capture is transparent or a white square with coloured noise.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\pro_head_test.ps1 -Out <dir>
#   -Exe <path>       game program, relative to the repo (default: the dev build)
#   -GameRoot <dir>   game files
#   -Env <k=v,...>    extra environment for the copies, e.g. NHL_COMPOSITE_READBACK=0 (the bug)
#
# Starts the local servers and two copies (scripts\e2e\online_test.ps1 -Otp; it needs two), drives
# only Player1: title, welcome, Featured > EA SPORTS Hockey League > My Pro > Edit Pro > Center,
# Apply (B) > Apply Changes and Continue. ~3 min. Results in -Out: shots, the extracted PNGs,
# Player1's log and summary.txt (PASS when the head's centre is opaque and not white).
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$Env = ""
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$ol = Join-Path $repo "out\online-local"
$Out = if ([IO.Path]::IsPathRooted($Out)) { $Out } else { Join-Path $repo $Out }
New-Item -ItemType Directory -Force $Out | Out-Null
$clock = [Diagnostics.Stopwatch]::StartNew()
$log = Join-Path $ol "p1\nhllegacy_p1.log"
$blaze = Join-Path $repo "out\online-test\blaze\blaze.log"
$summary = Join-Path $Out "summary.txt"
"pro_head_test.ps1 -Exe $Exe -Env '$Env' at $(Get-Date -Format s)" | Set-Content $summary
function Say([string]$s) { $l = "[pro-head {0,4:N0}s] $s" -f $clock.Elapsed.TotalSeconds; Write-Host $l; Add-Content $summary $l }
function Send([string[]]$lines) {
    $pad = Join-Path $ol "p1\pad.txt"
    for ($try = 1; ; $try++) {   # the game empties the file while it runs
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function Text([string]$path) {
    try { $fs = [IO.File]::Open($path, "Open", "Read", "ReadWrite,Delete") } catch { return "" }
    try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
}
function Draws {
    $m = [regex]::Matches((Text $log), "draws/frame=(\d+)")
    if ($m.Count) { [int]$m[$m.Count - 1].Groups[1].Value } else { 0 }
}
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $clock.Elapsed.TotalSeconds + $max
    while (-not (& $cond)) {
        if ($clock.Elapsed.TotalSeconds -ge $end) { throw "no $what after $max s" }
        Start-Sleep -Milliseconds 500
    }
    Say $what
}
function Shot([string]$name, [int]$waitMs) { Send @("wait $waitMs", "shot $name"); Start-Sleep -Milliseconds ($waitMs + 1500) }

$result = "FAIL"
try {
    foreach ($n in 1, 2) { Remove-Item (Join-Path $ol "p$n\pad.txt") -ErrorAction SilentlyContinue }
    Get-ChildItem (Join-Path $ol "p1") -Filter "ph_*.png" -ErrorAction SilentlyContinue | Remove-Item
    $env:NHL_FPS_CAP = "60"; $env:NHL_TEST_LIGHT = "1"; $env:NHL_LOG_ASSET_OPENS = "1"
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) { $k, $v = $kv -split "=", 2; Set-Item "Env:$k" $v }
    $ot = @{ Otp = $true; Count = 2; Exe = $Exe }
    if ($GameRoot) { $ot.GameRoot = $GameRoot }
    & (Join-Path $PSScriptRoot "online_test.ps1") @ot | Out-Null
    Say "started"
    # Language picker / legal screen (A) until the title, then START until signed in.
    Until "past the legal screen" 120 { if ((Text $log) -match "\[db-open\] db\\nhlng\.db") { $true } else { Send @("A 100"); Start-Sleep 2; $false } }
    Until "at the title" 90 { $d = Draws; $d -ge 55 -and $d -lt 85 }
    Until "signed in" 90 { if ((Text $blaze) -match "Player1: logged in") { $true } else { Send @("START"); Start-Sleep 3; $false } }
    Shot "ph_01_welcome" 8000
    Send @("A"); Shot "ph_02_main" 8000
    # Play, Leaderboards, Lobby, Customize, then Featured: EA SPORTS Hockey League is 5 down from
    # Play; My Pro 2 down; Edit Pro 1 down.
    Send @("DOWN", "wait 1000", "DOWN", "wait 1000", "DOWN", "wait 1000", "DOWN", "wait 1000", "DOWN", "wait 1500", "A"); Shot "ph_03_eashl" 6000
    Send @("DOWN", "wait 1000", "DOWN", "wait 1500", "A"); Shot "ph_04_mypro" 6000
    Send @("DOWN", "wait 1500", "A"); Shot "ph_05_editpro" 8000
    Send @("A"); Shot "ph_06_editor" 15000
    $before = (Text $log).Length
    Send @("B"); Shot "ph_07_apply" 3000
    Send @("UP", "wait 800", "UP", "wait 800", "A"); Shot "ph_08_saved" 12000
    $after = (Text $log).Substring($before)
    if ($after -match "\[composite-readback\] screenshot resolve \(caller ([0-9A-F]+)\)") { Say "capture resolve seen (caller $($Matches[1]))" }
    else { Say "WARNING: no screenshot resolve logged after Apply" }

    # The PNGs in the newest PROFILE save.
    $save = Get-ChildItem (Join-Path $ol "p1\user") -Recurse -File -Filter "PROFILE*" |
        Where-Object { $_.DirectoryName -notmatch "Headers" } | Sort-Object LastWriteTime | Select-Object -Last 1
    if (-not $save -or $save.LastWriteTime -lt (Get-Date).AddMinutes(-2)) { throw "no fresh PROFILE save" }
    $bytes = [IO.File]::ReadAllBytes($save.FullName)
    $sig = [byte[]](0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)
    $heads = @()
    for ($i = 0; $i -le $bytes.Length - 8; $i++) {
        if ($bytes[$i] -ne 0x89) { continue }
        $hit = $true; for ($k = 1; $k -lt 8; $k++) { if ($bytes[$i + $k] -ne $sig[$k]) { $hit = $false; break } }
        if (-not $hit) { continue }
        $j = $i + 8
        while ($j -lt $bytes.Length - 4 -and -not ($bytes[$j] -eq 0x49 -and $bytes[$j + 1] -eq 0x45 -and $bytes[$j + 2] -eq 0x4E -and $bytes[$j + 3] -eq 0x44)) { $j++ }
        $end = [Math]::Min($j + 8, $bytes.Length)
        $w = ([int]$bytes[$i + 18] -shl 8) -bor $bytes[$i + 19]; $h = ([int]$bytes[$i + 22] -shl 8) -bor $bytes[$i + 23]
        $png = Join-Path $Out ("profile_{0:X}_{1}x{2}.png" -f $i, $w, $h)
        [IO.File]::WriteAllBytes($png, $bytes[$i..($end - 1)])
        Say "extracted $(Split-Path -Leaf $png)"
        if ($w -eq 256 -and $h -eq 256) { $heads += $png }
        $i = $end - 1
    }
    if (-not $heads) { throw "no 256x256 head PNG in $($save.Name)" }
    # A face fills the centre with opaque skin and hair. A capture that read stale memory is
    # transparent there (empty memory) or near-white with coloured noise (the user's report).
    Add-Type -AssemblyName System.Drawing
    $bmp = [Drawing.Bitmap]::FromFile($heads[-1])
    try {
        $face = 0; $total = 0
        for ($y = 64; $y -lt 192; $y += 2) { for ($x = 64; $x -lt 192; $x += 2) {
            $c = $bmp.GetPixel($x, $y); $total++
            if ($c.A -gt 200 -and -not ($c.R -gt 235 -and $c.G -gt 235 -and $c.B -gt 235)) { $face++ }
        } }
    } finally { $bmp.Dispose() }
    $frac = $face / $total
    Say ("head centre opaque, not white: {0:P0}" -f $frac)
    $result = if ($frac -gt 0.5) { "PASS" } else { "FAIL" }
} catch {
    Say "FAILED: $_"
} finally {
    Get-ChildItem (Join-Path $ol "p1") -Filter "ph_*.png" -ErrorAction SilentlyContinue | Copy-Item -Destination $Out
    Copy-Item $log $Out -ErrorAction SilentlyContinue
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Say "result: $result"
}
if ($result -ne "PASS") { exit 1 }
