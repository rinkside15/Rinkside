# Unattended two-copy Online Team Play match on this PC: starts the local servers and
# two game copies (scripts\online_test.ps1 -Otp), drives both through
# Community > Lobby > Team Play Lobby with the scripted pads (src/dev_pad.cpp), P1
# creates a session, P2 joins it, they pick opposite sides, ready up, and play for
# -Seconds. Then everything is stopped and the logs, probe digests
# (probe_digest_<pid>.csv, NHL_PROBE=1) and screenshots are copied to -Out.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File scripts\otp_match.ps1 -Out <dir>
#   -Exe <path>        game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>    game files (default: the game\ junction beside -Exe)
#   -Seconds <n>       seconds of play after the intro (default 60; 180 with -Observer)
#   -Env <k=v,...>     extra environment for both copies, e.g. NHL_PROBE=1,NHL_DET_SYNCJOBS=1
#                      (every copy runs at NHL_FPS_CAP=60 unless -Env sets it)
#   -Lock <file>       game window lock, created exclusively before launch and deleted at
#                      the end (default D:\rinkside-wt\game-run.lock; "" = none)
#   -Budget <s>        stop everything when the run (from taking the lock) reaches this
#                      many seconds (default 570)
#   -Versus            an Online Versus match on the dedicated relay instead (Versus Lobby
#                      room, Select Teams, Select Jerseys; online_test.ps1 -VersusRelay). Set
#                      NHL_VERSUS_REPEAT=1 in -Env for the patched 2-player comm.
#   -Observer          also a third copy that watches (docs/netcode-research/observer-spec.md
#                      section 12): Blaze and the relay get a random observer key
#                      (NHL_DEDICATED_OBSERVER_KEY), the rig mints an observer for Player1's
#                      game (C1) and starts copy 3 at 127.0.0.4 (profile out\online-local\p3)
#                      with C4's env and -Env. It walks its own menus: no pad presses. Its
#                      probe digests are compared with the players' (digest_p*_p*.txt in -Out).
#                      Default -Budget 660.
#   -ObserverJoinAt <s> start the observer this many seconds into play (a mid-match join)
#                      instead of right after P2 joins the session
#   -WatchAt <s>       the website Watch path instead (spectating-test-plan.md 5.1): a third
#                      player copy (Player3) signs in and waits in the main menu; this many
#                      seconds into play the rig signs in to the match server as Player3 and
#                      presses Watch on the game, so the copy spectates through Blaze (C8) with
#                      no NHL_OBSERVER. Its digests are compared as -Observer's are.
#   -PeriodMinutes <n> every game's period length (Blaze's NHL_TEST_PERIOD_LENGTH): 1 makes a
#                      whole match a few minutes, for period ends and the final horn
#   -Tunnel            the copies' peer traffic, voice chat and invites through the match
#                      server's game tunnel, as online (online_test.ps1 -Tunnel)
#   -Slots             blue/green servers (online_test.ps1 -Slots): a redirector, Blaze slot a,
#                      the match server's api and tunnel processes
#   -SwitchAt <s>      with -Slots and -ToEnd (implied): a stand-in game (tools/test_slot_client.cs)
#                      holds a game on slot a (another match still on); this many seconds into play
#                      slot b starts, the redirector points at it and slot a drains, as
#                      tools/deploy/blaze_deploy.sh does. After the match: P1 tries to create a
#                      session on slot a (refused), the stand-in leaves, slot a exits; then the
#                      copies close and a fresh one (Player3) signs in, to slot b. Window captures
#                      (with the corner notice) land in <Out>\shots\p<N>_win_*.png.
#   -ToEnd             play until the match ends (both reports in), at most -Seconds; with
#                      -PeriodMinutes 1
#   -ClassicMenu       the game files have the menus from before the revamp (#95): the lobby
#                      is Community > Lobby
#
# Each step waits for what the copies and the Blaze server log (title passed, signed in,
# in the room, session created and joined, game started and loaded, puck dropped),
# polled every 0.5 s; presses within one screen sequence keep fixed waits, sized for
# the optimized build on an i7-8700K (a slower PC may need longer ones). A screenshot
# per step lands in <Out>\shots\p<N>_*.png to check where each copy was
# (p<N>_99_stuck.png when a step timed out). A profile that has never run
# (out\online-local\p<N>\user empty) gets the first-run prompts first.
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Exe = "out\build\win-amd64-vk-opt\nhllegacy.exe",
    [string]$GameRoot = "",
    [int]$Seconds = 60,
    [string]$Env = "",
    [string]$Lock = "D:\rinkside-wt\game-run.lock",
    [int]$Budget = 570,
    [switch]$Versus,
    [switch]$Observer,
    [int]$ObserverJoinAt = -1,
    [int]$WatchAt = -1,
    [int]$PeriodMinutes = 0,
    [switch]$Tunnel,
    [switch]$ClassicMenu,
    [switch]$Slots,
    [int]$SwitchAt = -1,
    [switch]$ToEnd
)
$ErrorActionPreference = "Stop"
if ($ObserverJoinAt -ge 0) { $Observer = $true }
if ($SwitchAt -ge 0) { $Slots = $true; $ToEnd = $true }
$watch = $WatchAt -ge 0
$copies = if ($watch) { 1, 2, 3 } else { 1, 2 }
# The observer boots and walks its own menus (observer_walk.cpp) after P2 joins or at
# -ObserverJoinAt, then catches up: 60 s of play would end before it is live.
if (($Observer -or $watch) -and -not $PSBoundParameters.ContainsKey("Seconds")) { $Seconds = 180 }
if (($Observer -or $watch) -and -not $PSBoundParameters.ContainsKey("Budget")) { $Budget = 660 }
$repo = Split-Path -Parent $PSScriptRoot
$ol = Join-Path $repo "out\online-local"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
$shots = Join-Path $Out "shots"
New-Item -ItemType Directory -Force $shots | Out-Null

function Say([string]$s) { Write-Host ("[otp-match {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s) }
function Send([int]$n, [string[]]$lines) {
    $pad = Join-Path $ol "p$n\pad.txt"
    for ($try = 1; ; $try++) {   # the game empties the file while it runs, so it can be locked briefly
        # (an IOException, or "Stream was not readable" when the game holds it mid-rewrite)
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch { if ($try -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}
function Both([string[]]$lines) { Send 1 $lines; Send 2 $lines }
function Shot([string]$name) { Both @("shot $name") }
# Draw calls per frame from [nhl-vk-fps]: title ~63, menus ~90-180, on the ice 1000+.
function Draws([int]$n) {
    $m = try {
        Select-String -Path (Join-Path $ol "p$n\nhllegacy_p$n.log") -Pattern "draws/frame=(\d+)" -ErrorAction Stop |
            Select-Object -Last 1
    } catch { $null }
    if ($m) { [int]$m.Matches[0].Groups[1].Value } else { 0 }
}
function Check { if ($clock.Elapsed.TotalSeconds -ge $Budget) { throw "over the $Budget s budget" } }

# The observer (-Observer): mint it for Player1's game, then start copy 3 with C4's env (and the
# -Env already in this session). Its relay is reached on loopback: the answer names the
# provider's public address, which this PC may not reach itself.
$obsKey = -join (1..32 | ForEach-Object { "{0:x}" -f (Get-Random -Maximum 16) })
$obsDelay = 0
function StartObserver {
    $answer = $null
    for ($try = 1; -not $answer; $try++) {
        try {
            $answer = Invoke-RestMethod "http://127.0.0.1:8082/nhl14/observers" -Method Post -TimeoutSec 10 `
                -Headers @{ "X-Observer-Key" = $obsKey } -ContentType "application/json" -Body '{"player":"Player1"}'
        } catch { if ($try -ge 3) { throw "observer mint failed: $_" }; Pause 3 }
    }
    $script:obsDelay = [int]$answer.delay
    Say "observer $($answer.name) minted: game $($answer.gameId), $($answer.mode), $($answer.delay) s behind"
    $dir = Join-Path $ol "p3"
    New-Item -ItemType Directory -Force (Join-Path $dir "user"), (Join-Path $dir "cache") | Out-Null
    $env:NHL_ONLINE_IP = "127.0.0.4"
    $env:NHL_PROFILE_NAME = $answer.name
    $env:NHL_ONLINE_TICKET = ""
    $env:NHL_ACCOUNT_TOKEN = ""
    $env:NHL_OBSERVER = "1"
    $env:NHL_OBSERVER_TOKEN = $answer.token
    $env:NHL_OBSERVER_STREAM = "127.0.0.1:" + ($answer.relay -split ":")[-1]
    $env:NHL_OBSERVER_MODE = $answer.mode
    # It walks its own menus through this file; the script adds only screenshots.
    $env:NHL_DEV_PAD = Join-Path $dir "pad.txt"
    Set-Content -Encoding ascii $env:NHL_DEV_PAD ""
    Start-Process -FilePath (Join-Path $repo $Exe) -WorkingDirectory $dir -ArgumentList @(
        "--game_data_root", "`"$GameRoot`"",
        "--user_data_root", "`"$(Join-Path $dir 'user')`"",
        "--cache_root", "`"$(Join-Path $dir 'cache')`"",
        "--log_file", "`"$(Join-Path $dir 'nhllegacy_p3.log')`""
    ) | Out-Null
    foreach ($k in "NHL_OBSERVER", "NHL_OBSERVER_TOKEN", "NHL_OBSERVER_STREAM", "NHL_OBSERVER_MODE", "NHL_DEV_PAD") { Remove-Item "Env:$k" }
    $script:obsStarted = $true
    $script:obsShotAt = $clock.Elapsed.TotalSeconds
}
# The observer's screen every 15 s from its start.
function ObserverShot {
    if (-not $obsStarted -or $clock.Elapsed.TotalSeconds - $obsShotAt -lt 15) { return }
    $script:obsShotAt = $clock.Elapsed.TotalSeconds
    Send 3 @("shot p3_obs_$([int]$clock.Elapsed.TotalSeconds)")
}
$obsStarted = $false
# -WatchAt: once signed in (it may be late, after the first-run prompts), Player3 goes past the
# welcome message and idles in the main menu, where the game takes an accepted invite.
$p3MenuAt = -1
function P3ToMenu {
    if (-not $watch -or $p3MenuAt -ge 0 -or -not (Blaze "Player3: logged in")) { return }
    Send 3 @("wait 8000", "A", "wait 4000", "shot p_03_main")
    $script:p3MenuAt = $clock.Elapsed.TotalSeconds
}
# Then it presses Watch on the website (the match server's POST /api/spectate).
function Watch {
    $line = Select-String -Path (Join-Path $repo "out\online-test\blaze\blaze.log") -Pattern "game (\d+): play started" | Select-Object -First 1
    $game = $line.Matches[0].Groups[1].Value
    $api = "http://127.0.0.1:8470/api"
    $token = (Invoke-RestMethod "$api/login" -Method Post -ContentType "application/json" -TimeoutSec 10 `
        -Body (@{ username = "Player3"; password = "online-test" } | ConvertTo-Json)).token
    $answer = Invoke-RestMethod "$api/spectate" -Method Post -ContentType "application/json" -TimeoutSec 10 `
        -Headers @{ Authorization = "Bearer $token" } -Body (@{ gameId = $game } | ConvertTo-Json)
    Say "Player3 pressed Watch on game $game ($($answer.status))"
    $script:obsStarted = $true
    $script:obsShotAt = $clock.Elapsed.TotalSeconds
}
function Pause([double]$s) { Check; Start-Sleep -Milliseconds ([int]($s * 1000)) }
# The Blaze server's log says when each copy signs in, joins the room, creates or joins
# the session, and when the game loads and the puck drops.
# A log being written can fail a read ("Stream was not readable"): that poll counts as not yet.
function Has([string]$path, [string]$pattern) {
    try { Select-String -Path $path -Pattern $pattern -Quiet -ErrorAction Stop } catch { $false }
}
function Blaze([string]$pattern) { Has (Join-Path $repo "out\online-test\blaze\blaze.log") $pattern }
function Marked([int]$n, [string]$text) { Has (Join-Path $ol "p$n\nhllegacy_p$n.log") "\[dev-pad\] mark $text" }
# Polls $cond every 0.5 s; after $max seconds takes a screenshot and fails the run.
function Until([string]$what, [int]$max, [scriptblock]$cond) {
    $end = $clock.Elapsed.TotalSeconds + $max
    while (-not (& $cond)) {
        if ($clock.Elapsed.TotalSeconds -ge $end) { Shot "p_99_stuck"; Pause 2; throw "no $what after $max s" }
        Pause 0.5
    }
    Say $what
}

# -SwitchAt: what tools/deploy/blaze_deploy.sh does on a server. Slot b starts and is healthy (its
# presence reached the match server), new sign-ins go to it, slot a drains.
$test = Join-Path $repo "out\online-test"
function MatchSlots {
    try {
        (Invoke-RestMethod "http://127.0.0.1:8470/api/server/tunnel" -Method Post -TimeoutSec 5 -ContentType "application/json" `
            -Headers @{ "X-Server-Key" = "online-test-key" } -Body '{"op":"presence"}').presence
    } catch { $null }
}
# The stand-in game: holds a game on slot a until the release file appears.
$client = Join-Path $test "slotclient"
$release = Join-Path $test "holder-release"
function StartHolder {
    $csc = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\Roslyn\csc.exe"
    $bin = Join-Path $repo "tools\blazeserver\bin\Debug\net8.0"
    $runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
    $null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
    New-Item -ItemType Directory -Force $client | Out-Null
    Copy-Item (Join-Path $bin '*.dll') $client
    $refs = @(Get-ChildItem (Join-Path $Matches[2] $Matches[1]) -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' } | ForEach-Object { '/r:' + $_.FullName }) +
            @(Get-ChildItem $client -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
    & $csc /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe /nowarn:1701 "/out:$client\slotclient.dll" @refs (Join-Path $repo "tools\test_slot_client.cs") | Out-Null
    '{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content (Join-Path $client 'slotclient.runtimeconfig.json')
    Remove-Item $release -ErrorAction SilentlyContinue
    $script:holder = Start-Process dotnet -ArgumentList "`"$client\slotclient.dll`"", 'session', '127.0.0.1', '16767', 'Holder1', '9001', 'create', "hold:`"$release`"" `
        -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $test "holder.log")
    Until "the stand-in game on slot a" 30 { Has (Join-Path $test "holder.log") "create ok" }
}
$holder = $null
# What a copy's window shows, the host's overlay (corner notice, chat) included: the pad's "shot"
# has only the game's own picture.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public static class RsWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[RsWin]::SetProcessDPIAware() | Out-Null
function WindowShot([int]$n, [string]$name) {
    $p = Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'" | Where-Object { $_.CommandLine -like "*online-local\p$n\user*" } | Select-Object -First 1
    if (-not $p) { return }
    $h = (Get-Process -Id $p.ProcessId).MainWindowHandle
    $r = New-Object RsWin+RECT
    if ($h -eq 0 -or -not [RsWin]::GetClientRect($h, [ref]$r) -or $r.R -le 0) { return }
    $bmp = New-Object Drawing.Bitmap $r.R, $r.B
    $g = [Drawing.Graphics]::FromImage($bmp)
    $dc = $g.GetHdc()
    [RsWin]::PrintWindow($h, $dc, 3) | Out-Null   # client area, full content (Vulkan/DirectX)
    $g.ReleaseHdc($dc); $g.Dispose()
    $bmp.Save((Join-Path $shots "p$($n)_win_$name.png")); $bmp.Dispose()
}
function SwitchSlots {
    StartHolder
    & (Join-Path $PSScriptRoot "online_test.ps1") -StartSlot b -Otp -VersusRelay:$Versus | Out-Null
    Until "slot b up" 90 { Has (Join-Path $test "blaze-b\blaze.log") "Zamboni3 rolling started" }
    Until "slot b's presence at the match server" 30 { $p = MatchSlots; $p -and $p.b -and $p.b.age -lt 10 }
    Set-Content -Encoding ascii (Join-Path $test "active-slot") "16768"
    New-Item -ItemType File (Join-Path $test "blaze\drain") -Force | Out-Null
    Until "slot a draining" 10 { Blaze "drain: started" }
    $script:switched = $clock.Elapsed.TotalSeconds
}
$switched = -1
# After the match on the draining slot a (the stand-in keeps it running): Player1 goes back to the
# lobby and tries to create a session, the stand-in leaves and slot a exits, then a fresh copy
# signs in to slot b.
function AfterSwitch {
    $refusals = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: createGame refused" -ErrorAction SilentlyContinue).Count
    $rooms = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count
    # The post-game screens (Advance), then back out of the box score to the lobby room.
    $post = @(); foreach ($i in 1..5) { $post += @("A", "wait 4000", "shot p_11_a$i") }
    foreach ($i in 1..3) { $post += @("B", "wait 5000", "shot p_11_b$i") }
    Send 1 $post
    Pause 40
    $back = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count -gt $rooms
    Say "Player1 back in a lobby room: $back"
    WindowShot 1 "11_back"
    Send 1 @("X", "wait 5000", "A", "wait 3000", "shot p_12_create")   # Create Session, as before the match
    $end = $clock.Elapsed.TotalSeconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $end -and @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: createGame refused" -ErrorAction SilentlyContinue).Count -le $refusals) { Pause 0.5 }
    $script:refused = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: createGame refused" -ErrorAction SilentlyContinue).Count -gt $refusals
    Say "Player1 new session refused on slot a: $refused"
    Pause 4
    WindowShot 1 "12_refused"
    Pause 6
    Send 1 @("shot p_13_after_refusal"); WindowShot 1 "13_after_refusal"
    # The other match on slot a ends: slot a exits.
    New-Item -ItemType File $release -Force | Out-Null
    Until "slot a exited" 60 { $slotA.HasExited }
    $script:slotAExit = $slotA.ExitCode
    Say "slot a exit code $slotAExit ($((Select-String -Path (Join-Path $test 'blaze\blaze.log') -Pattern 'drain: exiting: .*' | Select-Object -Last 1).Matches[0].Value))"
    Pause 15
    foreach ($n in 1, 2) { Send $n @("shot p_14_slot_a_gone"); WindowShot $n "14_slot_a_gone" }
    Pause 3
    # The players close the game; a fresh copy signs in through the redirector.
    Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'" | Where-Object { $_.CommandLine -like "*online-local\p[12]\user*" } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
    $api = "http://127.0.0.1:8470/api"
    try { Invoke-RestMethod "$api/register" -Method Post -ContentType "application/json" -TimeoutSec 10 -Body (@{ username = "Player3"; password = "online-test" } | ConvertTo-Json) | Out-Null } catch { }
    $token = (Invoke-RestMethod "$api/login" -Method Post -ContentType "application/json" -TimeoutSec 10 -Body (@{ username = "Player3"; password = "online-test" } | ConvertTo-Json)).token
    $dir3 = Join-Path $ol "p3"
    Remove-Item (Join-Path $dir3 "*.png"), (Join-Path $dir3 "nhllegacy_p3.log") -ErrorAction SilentlyContinue
    & (Join-Path $PSScriptRoot "online_local.ps1") -GameRoot $GameRoot -Exe $Exe -Count 3 -Only 3 -DevPad -Accounts ",,$token" | Out-Null
    Say "fresh copy Player3 started"
    $b = Join-Path $test "blaze-b\blaze.log"
    $t3 = @{ last = -9 }
    Until "Player3 past the title" 150 {
        if (-not (Has (Join-Path $dir3 "nhllegacy_p3.log") "\[db-open\] db\\nhlng\.db")) { Send 3 @("A 100") }
        elseif ((Draws 3) -ge 55 -and (Draws 3) -lt 85 -and $clock.Elapsed.TotalSeconds - $t3.last -ge 3) { Send 3 @("START"); $t3.last = $clock.Elapsed.TotalSeconds }
        (Draws 3) -ge 85
    }
    $end = $clock.Elapsed.TotalSeconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $end -and -not (Has $b "Player3: logged in")) { Pause 0.5 }
    if (-not (Has $b "Player3: logged in")) { Send 3 @("A", "wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 10000", "A") }
    Until "Player3 signed in to slot b" 120 { Has $b "Player3: logged in" }
    Send 3 @("wait 8000", "shot p_15_fresh_welcome", "A", "wait 5000", "shot p_16_fresh_main")
    Pause 15
    WindowShot 3 "16_fresh_main"
    $script:freshOk = (Has $b "Player3: logged in") -and -not (Has (Join-Path $test "blaze\blaze.log") "Player3")
    Say "fresh copy on slot b only: $freshOk; slot a exit code: $slotAExit"
}

if ($Lock) {
    while ($true) {
        try { New-Item -ItemType File $Lock -ErrorAction Stop | Out-Null; break }
        catch { Write-Host "[otp-match] waiting for $Lock"; Start-Sleep -Seconds 15 }
    }
}
$clock = [Diagnostics.Stopwatch]::StartNew()
$ok = $false
try {
    foreach ($n in 1, 2, 3) {
        # The game appends to its log: an old one would fool Draws and the "mark done" wait.
        Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_*.*"),
            (Join-Path $ol "p$n\nhllegacy_p$n.log") -ErrorAction SilentlyContinue
    }
    # Three copies uncapped want ~5 cores each; 60 fps leaves this PC's CPU to the sims.
    # The launcher's setting is untouched. -Env NHL_FPS_CAP=-1 runs uncapped.
    $env:NHL_FPS_CAP = "60"
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        Set-Item -Path "Env:$k" -Value $v
    }
    # Blaze (and the relays in its process) take observers with this key (Program.InitConfig).
    if ($Observer -or $watch) { $env:NHL_DEDICATED_OBSERVER_KEY = $obsKey }
    if ($PeriodMinutes -gt 0) { $env:NHL_TEST_PERIOD_LENGTH = "$PeriodMinutes" }
    # The match server's watcher lists and Watch button use Blaze's API with the same key.
    if ($watch) { $env:RINKSIDE_BLAZE_API = "http://127.0.0.1:8082/nhl14"; $env:RINKSIDE_OBSERVER_KEY = $obsKey }
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -VersusRelay:$Versus -Tunnel:$Tunnel -Count $copies.Count -Exe $Exe -GameRoot $GameRoot -Slots:$Slots | Out-Null
    Say "started"

    # A at the language picker (it ignores START and moves on by itself only after ~30 s) until
    # the legal screen opens db\nhlng.db (launch_time.ps1). Then the title: START is ignored until
    # the game is ready; the menus draw 85+ a frame, the title ~62.
    $last = @{ 1 = -9; 2 = -9; 3 = -9 }
    Until "past the title" 150 {
        foreach ($n in $copies) {
            $legal = Has (Join-Path $ol "p$n\nhllegacy_p$n.log") "\[db-open\] db\\nhlng\.db"
            if (-not $legal) { Send $n @("A 100"); continue }
            $d = Draws $n
            if ($d -ge 55 -and $d -lt 85 -and $clock.Elapsed.TotalSeconds - $last[$n] -ge 3) {
                if ($last[$n] -lt 0) { Send $n @("shot p_01_title") }
                Send $n @("START"); $last[$n] = $clock.Elapsed.TotalSeconds
            }
        }
        @($copies | Where-Object { (Draws $_) -lt 85 }).Count -eq 0
    }
    # A profile that never finished the first-run prompts (gamer type, gameplay style, controller
    # settings, favorite team, tutorial) stops there and never goes online, whether or not its
    # folder exists: answer them for a copy not signed in soon after the title.
    $end = $clock.Elapsed.TotalSeconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $end -and @($copies | Where-Object { -not (Blaze "Player$($_): logged in") }).Count -gt 0) { Pause 0.5 }
    foreach ($n in $copies) {
        if (-not (Blaze "Player$($n): logged in")) {
            Say "Player$n at the first-run prompts"
            Send $n @("A", "wait 8000", "A", "wait 8000", "A", "wait 8000", "A", "wait 10000", "A")
        }
    }
    # "Connecting to the RinkSide servers", the welcome message (Continue), then the room list
    # and the room. Each copy goes as soon as it is signed in. The menus are the installed
    # pack's: since the menu revamp (#95) the main menu has no Community, and the lobby is
    # Featured > EA SPORTS Hockey League (4 down from Play) > Lobby (1 down).
    $room = if ($Versus) { @("A", "wait 6000") }   # Versus Lobby (the first room)
            else { @("DOWN", "wait 1500", "A", "wait 6000") }   # Team Play Lobby
    # The welcome is up within ~8 s of the sign-in (observer_walk.cpp waits as long); an A
    # before it shifts every later press (run watch-6 ended in Leaderboards).
    $toRoom = @("wait 8000", "shot p_02_welcome", "A", "wait 5000", "shot p_03_main",
        "DOWN", "wait 800", "DOWN", "wait 800", "DOWN", "wait 800", "DOWN", "wait 1500", "A", "wait 5000",
        "DOWN", "wait 1500", "A", "wait 6000", "shot p_04_rooms") + $room
    # A game install from before the menu revamp: Community (1 down) > Lobby (1 down).
    if ($ClassicMenu) {
        $toRoom = @("wait 8000", "shot p_02_welcome", "A", "wait 5000", "shot p_03_main",
            "DOWN", "wait 1500", "A", "wait 4000", "DOWN", "wait 1500", "A", "wait 6000", "shot p_04_rooms") + $room
    }
    $sent = @{}
    Until "both in the room" 120 {
        foreach ($n in 1, 2) {
            if (-not $sent[$n] -and (Blaze "Player$($n): logged in")) { Send $n $toRoom; $sent[$n] = $true }
        }
        P3ToMenu
        (Blaze "Player1: joinRoom") -and (Blaze "Player2: joinRoom")
    }
    Pause 2   # the room's screen
    Shot "p_05_room"
    Send 1 @("X", "wait 5000", "A")                  # Create Session (defaults: Unranked)
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    Shot "p_05b_created"
    # P2: the room list is sorted by gamertag, so Player1 (in a game) is first. Versus
    # joins about 16 s after creation, as the old script did. Some Versus joins end in
    # "This game session is no longer available" at either delay, with the old script too.
    $settle = if ($Versus) { 9000 } else { 2000 }
    Send 2 @("wait $settle", "A", "wait 3000", "A", "wait 3000", "A")   # Player1 > Join Game Session > OK
    Until "joined" 30 { Blaze "Player2: connection to Player2 CONNECTED" }
    if ($Observer -and $ObserverJoinAt -lt 0) {
        StartObserver
        # It boots and signs in first (~85 s): the players wait at side select so it joins
        # before the match, as "from the start" means (a join after the start is -ObserverJoinAt).
        Until "the observer joined" 180 { Blaze "observer @Observer1 joined in slot" }
    }
    # Sides, Set Ready, then Starting Lineups (Versus: Select Jerseys): Advance.
    $sides = @("wait 5000", "shot p_06_sides", "PAD", "wait 2500", "A", "wait 5000", "shot p_07_lineups", "A",
        "wait 4000", "mark lineups")
    Send 1 ($sides -replace "^PAD$", "LEFT"); Send 2 ($sides -replace "^PAD$", "RIGHT")
    Until "past the lineups" 40 { (Marked 1 "lineups") -and (Marked 2 "lineups") }
    # Position Lock: Set Ready (position: Any). The server moves both copies off the lineups
    # together, sometimes after the press, so press again (both at once: neither was ready)
    # until the server starts the game.
    for ($try = 1; -not (Blaze "advanceGameState"); $try++) {
        if ($try -gt 6) { Shot "p_99_stuck"; Pause 2; throw "never left the lobby" }
        Shot "p_08_poslock$try"
        Both @("A")
        for ($i = 0; $i -lt 12 -and -not (Blaze "advanceGameState"); $i++) { Pause 0.5 }
    }
    Until "loaded" 90 { Blaze "All players are done loading" }
    # The intro: skip it until the puck drops.
    $script:skip = -9
    Until "play started" 60 {
        if ($clock.Elapsed.TotalSeconds - $script:skip -ge 2) { Both @("A"); $script:skip = $clock.Elapsed.TotalSeconds }
        Blaze "game \d+: play started"
    }
    Shot "p_09_play"
    if ($Slots) {   # slot a's process, for its exit code
        $slotA = Get-Process -Id ([int](Get-Content (Join-Path $test "blaze\blaze.pid"))); $null = $slotA.Handle
    }
    Say "on the ice: playing $(if ($ToEnd) { 'to the end, at most ' })$Seconds s"
    # Each copy skates its player around (different patterns, so the inputs differ).
    $moves = @{ 1 = @("LX 24000 1500", "LY 24000 1500", "A", "LX -24000 1500", "LY -24000 1500", "X")
                2 = @("LY -24000 1200", "LX -24000 1800", "X", "LY 24000 1200", "LX 24000 1800", "A") }
    if ($ToEnd) {
        # 8 s of moves at a time, so little is left queued when the match ends; the A presses take
        # the intermissions too.
        $script:sentAt = -99; $script:chunk = 0
        $playStart = $clock.Elapsed.TotalSeconds
        $script:noticeShot = @{}
        $game = [regex]::Match((Get-Content (Join-Path $test "blaze\blaze.log") -Raw), "game (\d+): play started").Groups[1].Value
        Until "the match's end (both reports in)" ($Seconds + 30) {
            # The corner notice shows for 15 s once it changes: capture it as it comes.
            foreach ($n in 1, 2) {
                if ($switched -ge 0 -and -not $noticeShot[$n] -and (Has (Join-Path $ol "p$n\nhllegacy_p$n.log") "\[update\] .*restart RinkSide")) {
                    Start-Sleep -Seconds 2; WindowShot $n "notice"; $noticeShot[$n] = $true
                    Say "Player$n's corner notice: update ready"
                }
            }
            if ($clock.Elapsed.TotalSeconds - $sentAt -ge 8) {
                foreach ($n in 1, 2) { Send $n ($moves[$n] + @("wait 1760") + $(if ($chunk % 8 -eq 7) { @("shot p$($n)_play_$chunk") } else { @() })) }
                $script:sentAt = $clock.Elapsed.TotalSeconds; $script:chunk++
            }
            if ($SwitchAt -ge 0 -and $switched -lt 0 -and $clock.Elapsed.TotalSeconds - $playStart -ge $SwitchAt) { SwitchSlots }
            @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "submitGameReport \[" -ErrorAction SilentlyContinue |
                Where-Object { $_.Line -like "*<- req*" }).Count -ge 2
        }
        Pause 10   # the last moves queued run out
        Shot "p_10_end"
        foreach ($n in 1, 2) { WindowShot $n "10_end" }
        if ($SwitchAt -ge 0) { AfterSwitch }
    } else {
    foreach ($n in 1, 2) {
        $plan = @("mark ingame")
        $loops = [int]($Seconds / 8)
        for ($i = 0; $i -lt $loops; $i++) {
            $plan += $moves[$n] + @("wait 1760")   # 8 s a loop
            if ($i % 8 -eq 7) { $plan += "shot p$($n)_play_$i" }
        }
        Send $n ($plan + @("shot p_10_end", "mark done"))
    }
    $playStart = $clock.Elapsed.TotalSeconds
    Until "the end of play" ($Seconds + 30) {
        if ($Observer -and -not $obsStarted -and $clock.Elapsed.TotalSeconds - $playStart -ge $ObserverJoinAt) { StartObserver }
        P3ToMenu
        if ($watch -and -not $obsStarted -and $clock.Elapsed.TotalSeconds - $playStart -ge $WatchAt -and
            $p3MenuAt -ge 0 -and $clock.Elapsed.TotalSeconds - $p3MenuAt -ge 10) { Watch }
        ObserverShot
        Marked 1 "done"
    }
    }
    # The observer runs behind by the delay (and a late joiner by its fast-forward): let it catch up.
    if ($obsStarted) { Pause ([Math]::Min($obsDelay + 20, [Math]::Max(0, $Budget - 30 - [int]$clock.Elapsed.TotalSeconds))) }
    $ok = $true
    Say "done"
} catch {
    Say "FAILED: $_"
} finally {
    & (Join-Path $PSScriptRoot "online_test.ps1") -Stop | Out-Null
    Start-Sleep -Seconds 2
    foreach ($n in 1, 2, 3) {
        if ($n -eq 3 -and -not ($obsStarted -or $watch -or $SwitchAt -ge 0)) { continue }
        $d = Join-Path $ol "p$n"
        Copy-Item (Join-Path $d "nhllegacy_p$n.log") $Out -ErrorAction SilentlyContinue
        foreach ($csv in Get-ChildItem (Join-Path $d "probe_*.*") -ErrorAction SilentlyContinue) {
            Copy-Item $csv.FullName (Join-Path $Out "p$($n)_$($csv.Name)")
        }
        foreach ($png in Get-ChildItem (Join-Path $d "*.png") -ErrorAction SilentlyContinue) {
            $name = if ($png.Name -like "p_*") { "p$n" + $png.Name.Substring(1) } else { $png.Name }
            Move-Item $png.FullName (Join-Path $shots $name) -Force
        }
    }
    Copy-Item (Join-Path $repo "out\online-test\blaze\blaze.log") $Out -ErrorAction SilentlyContinue
    if ($Slots) {
        Copy-Item (Join-Path $test "blaze-b\blaze.log") (Join-Path $Out "blaze-b.log") -ErrorAction SilentlyContinue
        Copy-Item (Join-Path $test "redirector\blaze.log") (Join-Path $Out "redirector.log") -ErrorAction SilentlyContinue
        Copy-Item (Join-Path $test "matchserver.log"), (Join-Path $test "tunnel.log") $Out -ErrorAction SilentlyContinue
    }
    # The observer's digests against the players' (observer-spec section 7), from p1/p2's kickoff.
    $digests = 1..3 | ForEach-Object { Get-ChildItem $Out -Filter "p$($_)_probe_digest_*.csv" -ErrorAction SilentlyContinue | Select-Object -First 1 }
    if ($obsStarted -and @($digests | Where-Object { $_ }).Count -eq 3) {
        $compare = Join-Path $repo "tools\digest_compare.py"
        py $compare $digests[0].FullName $digests[1].FullName | Set-Content (Join-Path $Out "digest_p1_p2.txt")
        $kick = Select-String -Path (Join-Path $Out "digest_p1_p2.txt") -Pattern "kickoff: (\d+)" | Select-Object -First 1
        $kickArgs = if ($kick) { @("--kickoff", $kick.Matches[0].Groups[1].Value) } else { @() }
        foreach ($pair in @(@(0, 2, "p1_p3"), @(1, 2, "p2_p3"))) {
            py $compare $digests[$pair[0]].FullName $digests[$pair[1]].FullName @kickArgs | Set-Content (Join-Path $Out "digest_$($pair[2]).txt")
        }
        foreach ($f in "p1_p2", "p1_p3", "p2_p3") {
            $first = Select-String -Path (Join-Path $Out "digest_$f.txt") -Pattern "first differing tick|identical on every" | Select-Object -First 1
            Say "digests $f`: $(if ($first) { $first.Line } else { 'no common ticks' })"
        }
    } elseif ($obsStarted) { Say "digests: not all three copies wrote one (run with -Env NHL_PROBE=1)" }
    if ($ToEnd -and $digests[0] -and $digests[1]) {
        py (Join-Path $repo "tools\digest_compare.py") $digests[0].FullName $digests[1].FullName | Set-Content (Join-Path $Out "digest_p1_p2.txt")
        $first = Select-String -Path (Join-Path $Out "digest_p1_p2.txt") -Pattern "first differing tick|identical on every" | Select-Object -First 1
        Say "digests p1_p2: $(if ($first) { $first.Line } else { 'no common ticks' })"
        foreach ($n in 1, 2) {
            $last = Select-String -Path (Join-Path $Out "nhllegacy_p$n.log") -Pattern "\[sync-check\] .*" -ErrorAction SilentlyContinue | Select-Object -Last 1
            Say "Player$n $(if ($last) { $last.Matches[0].Value } else { 'no [sync-check] line' })"
        }
    }
    if ($holder -and -not $holder.HasExited) { Stop-Process -Id $holder.Id -Force -ErrorAction SilentlyContinue }
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    Say "stopped; results in $Out"
}
if (-not $ok) { exit 1 }
