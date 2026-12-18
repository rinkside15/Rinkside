# Unattended two-copy Online Team Play match on this PC: starts the local servers and
# two game copies (tools\e2e\online_test.ps1 -Otp), drives both through
# Y > Team Play Lobby with the scripted pads (shared/diagnostics/dev_pad.cpp), P1
# creates a session, P2 joins it, they pick opposite sides, ready up, and play for
# -Seconds. Then everything is stopped and the logs, probe digests
# (probe_digest_<pid>.csv, NHL_PROBE=1) and screenshots are copied to -Out.
#
# Usage (from the repo root):
#   powershell -ExecutionPolicy Bypass -File tools\e2e\otp_match.ps1 -Out <dir>
#   -Exe <path>        game program, relative to the repo (default: the optimized build)
#   -GameRoot <dir>    game files (default: the game\ junction beside -Exe)
#   -Seconds <n>       seconds of play after the intro (default 60; 180 with -Observer)
#   -Env <k=v,...>     extra environment for both copies, e.g. NHL_PROBE=1,NHL_DET_SYNCJOBS=1
#                      (every copy runs at NHL_FPS_CAP=60 unless -Env sets it)
#   -Lock <file>       game window lock, created exclusively before launch and deleted at
#                      the end (default D:\rinkside-wt\game-run.lock; "" = none)
#   -Budget <s>        stop everything when the run (from taking the lock) reaches this
#                      many seconds (default 570)
#   -Versus            an Online Versus match on the dedicated relay instead: both copies search
#                      Ranked Quick Match (Online Versus Play), are matched, then Advance through
#                      Select Teams and Select Jerseys (online_test.ps1 -VersusRelay). With
#                      -PeriodMinutes 1 a whole match takes a few minutes. Set
#                      The patched 2-player comm is on by default (NHL_VERSUS_REPEAT=0 off).
#   -Observer          also a third copy that watches (documentation/archive/netcode-research/observer-spec.md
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
#   -SwitchAt <s>      with -Slots (implied): a stand-in game (tools/tests/test_slot_client.cs) holds a
#                      game on slot a (another match still on) and slot b starts while the match
#                      loads; this many seconds into play the redirector points at slot b and slot a
#                      drains, as tools/deploy/blaze_deploy.sh does. After -Seconds more of play
#                      (default 20) both players leave the match from the pause menu; with -ToEnd
#                      they play it to the end instead (a release check: 10-30 min). Then P1 tries
#                      to create a session on slot a (refused), the stand-in leaves, slot a exits,
#                      the copies close (once both showed the scorebug notice) and a fresh one
#                      (Player3, booted at the switch and held at the title) signs in, to slot b.
#                      Window captures land in <Out>\shots\p<N>_win_*.png.
#   -Leave             after -Seconds of play, both players leave from the online pause menu
#                      (Resume Game, Exit: DOWN, A must reach the quit prompt; p<N>_pause.png
#                      shows the menu): fails if Exit is missing from it
#   -ToEnd             play until the match ends (both reports in), at most -Seconds; with
#                      -PeriodMinutes 1
#   -BlazeApi          the Blaze server's keyed HTTP API on and the match server's --blaze-api to it
#                      (online_test.ps1 -BlazeApi): the EASHL line (lobby card, level card); with -Database
#   -PostGame <n>      with -ToEnd: after the end, n rounds of (window capture p<N>_win_post_<i>, pad shot p<N>_post_<i>, A) 4 s apart on
#                      both copies (the post-game screens, e.g. a level up)
#   -Direct            (implies -Versus, -Tunnel) the matched pair plays peer hosted over the direct path
#                      (online/client/network/direct_path.h): Blaze's PeerMarginMs -1000 (RINKSIDE_PEER_MARGIN_MS)
#                      makes it pick peer hosted whenever the direct probe answers, and NHL_DIRECT=force
#                      sends direct on this PC (where the tunnel is as fast). Checks Blaze chose peer
#                      hosted and both copies sent game traffic direct. Use with -ToEnd -PeriodMinutes 1.
#   -DirectCut <s>     (implies -Direct) the direct path dies <s> s into direct play on both copies
#                      (NHL_DIRECT_CUT_AFTER): both must go back through the tunnel and the match go on
#                      to its end with identical digests
#   -PeerTunnel        (implies -Versus, -Tunnel) the baseline for -Direct: Blaze VersusOnGameServer
#                      false (RINKSIDE_VERSUS_PEER=1) and NHL_DIRECT=0, so the pair plays peer hosted
#                      through the tunnel as before game servers and the direct path
#   -Shootout          (implies -Versus) an Online Shootout match instead: Play > Online > Online
#                      Shootout, Ranked Quick Match; a whole match is a shootout (a few minutes).
#   -HandsOn <n>       a person plays Player<n> with a real controller (NHL_DEV_PAD_REAL=1 and
#                      NHL_INPUT_FOCUS=1 on every copy: the pad drives the window in front); the
#                      rig still walks the menus but sends that copy no play moves.
#   -ChatCheck         with -ToEnd (implied): text chat around the match (online/client/social/chat.h). In play
#                      both copies' global room must be closed and Player1's game line reach
#                      Player2; after the end the global room opens again, the game room carries
#                      a line both ways on the post-game screens, then Player2 presses A until it
#                      has left the game (chat cleared) and Player1's next line must not reach it.
#                      Window captures p<N>_win_chat_*.png.
#   -Database <conn>   PostgreSQL for Blaze (online_test.ps1 -Database): EASHL stats and levels
#   -ClassicMenu       the game files have the menus from before the revamp (#95): the lobby
#                      is Community > Lobby
#   -InviteKeyCheck    (Team Play, implies -Tunnel) Player1 presses the left stick in the main
#                      menu, the room, side select and the loading screen: RinkSide's invite
#                      list must open at side select only ("[online] invite friends" in its
#                      log; B closes it). One verdict per screen, shots p_inv_*.png.
#   -PointerMenu       Two copies use pointer, keyboard and pad through team and jersey selection.
#   -CustomLobby       Two copies create and join a password-protected lobby.
#   -SessionGrid       Three copies. Player2 browses a 5v5 and a 3v3 and joins the latter.
#   -FormatSwitch      Two copies exercise settings, host setup, reselecting sides and expanding.
#   -JoinerInvite      (Team Play, implies -Tunnel) a third copy (Player3, Player2's friend) waits in
#                      the main menu; once Player2 has JOINED Player1's session, Player2 invites
#                      Player3 from side select (left stick, A), Player3 accepts and must reach the
#                      same side select. The run ends there (no match).
#
# Each step waits for what the copies and the Blaze server log (title passed, signed in,
# in the room, session created and joined, game started and loaded, puck dropped),
# polled every 0.5 s. Up to the session join (and Team Play to the end) each menu is pressed as
# soon as the copy's front end says the screen takes input (NHL_APT_TRACE=1, on in every copy);
# Versus's Select Teams and Select Jerseys, and -ClassicMenu, keep fixed waits sized for the
# optimized build on an i7-8700K. Copies whose
# profiles are past the first-run prompts boot with NHL_FAST_BOOT=4 (-Env overrides both).
# <Out>\summary.txt has every step with its time and, at the end, PASS/FAIL per check. A screenshot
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
    [switch]$ToEnd,
    [switch]$Leave,
    [int]$PostGame = 0,
    [switch]$BlazeApi,
    [string]$Database = "",
    [switch]$PointerMenu,
    [switch]$CustomLobby,
    [switch]$SessionGrid,
    [switch]$FormatSwitch,
    [switch]$InviteKeyCheck,
    [switch]$JoinerInvite,
    [switch]$ChatCheck,
    [int]$HandsOn = 0,
    [switch]$Shootout,
    [switch]$Direct,
    [switch]$PeerTunnel,
    [int]$DirectCut = -1
)
if (-not $env:NHL_MUTE) { $env:NHL_MUTE = "1" }   # test copies stay silent (NHL_MUTE=0 to hear them)
$ErrorActionPreference = "Stop"
if ($InviteKeyCheck -or $JoinerInvite) { $Tunnel = $true }   # the invite list is a tunnel (online) feature
if ($ObserverJoinAt -ge 0) { $Observer = $true }
if ($SwitchAt -ge 0) { $Slots = $true }
if ($ChatCheck) {
    $ToEnd = $true
    # The relay's lag kick ends a Versus game early when one loaded copy falls behind on this PC
    # (run chat-check-1209-vs2: Player2 kicked after 31 s): the chat checks need the real end.
    $env:NHL_DEDICATED_LAGKICK = "0"
}
# The switch without -ToEnd: -Seconds is the play after the switch.
if ($SwitchAt -ge 0 -and -not $ToEnd -and -not $PSBoundParameters.ContainsKey("Seconds")) { $Seconds = 20 }
if ($DirectCut -ge 0) { $Direct = $true }
if ($Direct) { $Versus = $true; $Tunnel = $true; $env:RINKSIDE_PEER_MARGIN_MS = "-1000" } else { Remove-Item Env:RINKSIDE_PEER_MARGIN_MS -ErrorAction SilentlyContinue }
if ($PeerTunnel) { $Versus = $true; $Tunnel = $true; $env:RINKSIDE_VERSUS_PEER = "1" } else { Remove-Item Env:RINKSIDE_VERSUS_PEER -ErrorAction SilentlyContinue }
if ($Shootout) { $Versus = $true }   # the Versus flow, Online Shootout instead of Online Versus Play
$gated = -not ($Versus -or $ClassicMenu)
# Versus walks the same gated menus to its room: fixed presses lost one on the main menu and
# landed on Online Versus's quick match (run custom-debug-2026-11-27\relay-versus).
$gatedMenu = -not $ClassicMenu
$watch = $WatchAt -ge 0
$copies = if ($watch -or $JoinerInvite -or $SessionGrid) { 1, 2, 3 } else { 1, 2 }
# The observer boots and walks its own menus (observer_walk.cpp) after P2 joins or at
# -ObserverJoinAt, then catches up: 60 s of play would end before it is live.
if (($Observer -or $watch) -and -not $PSBoundParameters.ContainsKey("Seconds")) { $Seconds = 180 }
if (($Observer -or $watch) -and -not $PSBoundParameters.ContainsKey("Budget")) { $Budget = 660 }
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$ol = Join-Path $repo "out\online-local"
if (-not $GameRoot) { $GameRoot = Join-Path (Split-Path (Join-Path $repo $Exe)) "game" }
$shots = Join-Path $Out "shots"
New-Item -ItemType Directory -Force $shots | Out-Null
$shots = (Resolve-Path $shots).Path   # .NET (window captures) resolves against its own current folder
. (Join-Path $PSScriptRoot "logscan.ps1")

$summary = Join-Path $Out "summary.txt"
function Say([string]$s) {
    $line = "[otp-match {0,4}s] {1}" -f [int]$clock.Elapsed.TotalSeconds, $s
    Write-Host $line
    # A reader watching the summary (tail, a monitor) can hold it for a moment: retry, never fail the run.
    for ($try = 1; $try -le 20; $try++) {
        try { Add-Content -Path $summary -Value $line -ErrorAction Stop; return } catch { Start-Sleep -Milliseconds 100 }
    }
}
# The first game's topology as Blaze set it: C# logs the game's NTOP, the Rust server one
# ServerGame line per game ("game N: Dedicated on host:port", "game N: peer hosted", "... no game
# server instance: peer hosted").
function GameTopology([string]$blazeLog) {
    $m = Select-String -Path $blazeLog -Pattern "mNetworkTopology\(NTOP\) = (CLIENT_SERVER_\w+)|\[ServerGame\]\[INFO\]: game \d+: (Dedicated on|peer hosted|.* peer hosted)" -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $m) { return "" }
    if ($m.Matches[0].Groups[1].Success) { return $m.Matches[0].Groups[1].Value }
    if ($m.Matches[0].Groups[2].Value -eq "Dedicated on") { "CLIENT_SERVER_DEDICATED" } else { "CLIENT_SERVER_PEER_HOSTED" }
}
# A PASS/FAIL line for summary.txt's verdict block.
$verdicts = @()
function Verdict([string]$what, $pass, [string]$detail = "") {
    $script:verdicts += "{0} {1}{2}" -f $(if ([bool]$pass) { "PASS" } else { "FAIL" }), $what, $(if ($detail) { ": $detail" } else { "" })
}
function Send([int]$n, [string[]]$lines) {
    $pad = Join-Path $ol "p$n\pad.txt"
    for ($try = 1; ; $try++) {   # the game empties the file while it runs, so it can be locked briefly
        # (an IOException, or "Stream was not readable" when the game holds it mid-rewrite)
        try { Add-Content -Path $pad -Value ($lines -join "`r`n"); return }
        catch { if ($try -ge 60) { throw }; Start-Sleep -Milliseconds 100 }   # up to 6 s (run direct-2: 2 s was not enough)
    }
}
function Both([string[]]$lines) { Send 1 $lines; Send 2 $lines }
function Shot([string]$name) { Both @("shot $name") }
# Draw calls per frame from [nhl-vk-fps]: title ~63, menus ~90-180, on the ice 1000+.
function Draws([int]$n) {
    $m = LogMatch (Join-Path $ol "p$n\nhllegacy_p$n.log") "draws/frame=(\d+)" -Last
    if ($m) { [int]$m.Groups[1].Value } else { 0 }
}
function Check { if ($clock.Elapsed.TotalSeconds -ge $Budget) { throw "over the $Budget s budget" } }
# -InviteKeyCheck: Player1 taps the left stick on screen $where; the invite list must open
# there ($open) or not. An open list is closed with B.
function InviteKey([string]$where, [bool]$open) {
    if (-not $InviteKeyCheck) { return }
    $from = LogSize 1
    Send 1 @("LS 300", "wait 1500", "shot p_inv_$where")
    $end = $clock.Elapsed.TotalSeconds + 3
    while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom 1 $from) -notmatch "\[online\] invite friends") { Start-Sleep -Milliseconds 100 }
    $opened = (LogFrom 1 $from) -match "\[online\] invite friends"
    Say "invite key at $($where): list $(if ($opened) { 'opened' } else { 'stayed shut' })"
    Verdict "invite list on the left stick at $where" ($opened -eq $open) $(if ($open) { "expected to open" } else { "expected to stay shut" })
    if ($opened) { Send 1 @("wait 1800", "B", "wait 800"); Pause 3 }
}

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
    Send 3 @("wait 8000", "shot p_03_main")
    $script:p3MenuAt = $clock.Elapsed.TotalSeconds
}
# Then it presses Watch on the website (the match server's POST /api/spectate).
function Watch {
    $game = (LogMatch (Join-Path $repo "out\online-test\blaze\blaze.log") "game (\d+): play started").Groups[1].Value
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
function Has([string]$path, [string]$pattern) { [bool](LogMatch $path $pattern) }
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
# Copy n's log from byte $from on (the game keeps writing it; "" while it can't be read).
function LogOf([int]$n) { Join-Path $ol "p$n\nhllegacy_p$n.log" }
function LogSize([int]$n) { try { (Get-Item (LogOf $n) -ErrorAction Stop).Length } catch { 0 } }
function LogFrom([int]$n, [long]$from) {
    try {
        $fs = [IO.File]::Open((LogOf $n), "Open", "Read", "ReadWrite, Delete")
        try { $null = $fs.Seek($from, "Begin"); (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
    } catch { "" }
}
# Sends $press to copies $who, then waits until each one's log after its press matches $until:
# the front end's trace (NHL_APT_TRACE) names a screen's file as it opens and logs
# "onAnimateInComplete" when it takes input, "Flow menu change: true" for a menu.
function Go([string]$what, [int[]]$who, [string[]]$press, [string]$until, [int]$max = 30) {
    $from = @{}
    foreach ($n in $who) { $from[$n] = LogSize $n; Send $n $press }
    Until $what $max { @($who | Where-Object { (LogFrom $_ $from[$_]) -notmatch $until }).Count -eq 0 }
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
    $bin = Join-Path $repo "online\blazeserver\bin\Debug\net8.0"
    $runtime = (& dotnet --list-runtimes | Where-Object { $_ -match '^Microsoft.NETCore.App 8\.' } | Select-Object -Last 1)
    $null = $runtime -match '^Microsoft.NETCore.App (\S+) \[(.+)\]$'
    New-Item -ItemType Directory -Force $client | Out-Null
    Copy-Item (Join-Path $bin '*.dll') $client
    $refs = @(Get-ChildItem (Join-Path $Matches[2] $Matches[1]) -Filter '*.dll' | Where-Object { $_.Name -match '^(System|Microsoft|netstandard|mscorlib)' -and $_.Name -notmatch 'Native' } | ForEach-Object { '/r:' + $_.FullName }) +
            @(Get-ChildItem $client -Filter '*.dll' | ForEach-Object { '/r:' + $_.FullName })
    & $csc /nologo /noconfig /nostdlib /langversion:latest /nullable:disable /target:exe /nowarn:1701 "/out:$client\slotclient.dll" @refs (Join-Path $repo "tools\tests\test_slot_client.cs") | Out-Null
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
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, int w, int l);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@
[RsWin]::SetProcessDPIAware() | Out-Null
# Exercise the ImGui window input path on this rig copy without moving the system cursor.
function LobbyInput([int]$n, [int]$x, [int]$y, [string]$typed = "", [int]$virtualKey = 0) {
    $p = Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'" | Where-Object { $_.CommandLine -like "*online-local\p$n\user*" } | Select-Object -First 1
    $h = (Get-Process -Id $p.ProcessId).MainWindowHandle
    $r = New-Object RsWin+RECT
    if (!$h -or ![RsWin]::GetClientRect($h, [ref]$r)) { throw "missing lobby window" }
    if ($virtualKey) {
        [void][RsWin]::PostMessage($h,0x100,$virtualKey,1)
        Pause 0.15
        [void][RsWin]::PostMessage($h,0x101,$virtualKey,1)
    } elseif ($typed) {
        foreach ($ch in $typed.ToCharArray()) { [void][RsWin]::PostMessage($h,0x102,[int]$ch,1) }
    } else {
        $pos = ([int]($x*$r.R/1280)) -bor ([int]($y*$r.B/720) -shl 16)
        [void][RsWin]::PostMessage($h,0x200,0,$pos)
        Pause 0.12
        [void][RsWin]::PostMessage($h,0x201,1,$pos)
        Pause 0.15
        [void][RsWin]::PostMessage($h,0x202,0,$pos)
    }
    Pause 0.4
}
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
    # A capture is evidence, never a verdict: one that can't be saved must not end the run.
    try { $bmp.Save((Join-Path $shots "p$($n)_win_$name.png")) } catch { Say "window shot p$($n)_win_$name not saved: $($_.Exception.Message)" }
    finally { $bmp.Dispose() }
}
# -ChatCheck (online/client/social/chat.h): the global room is closed from the loading screen until the match is
# over, the game room carries lines in play and on the post-game screens, and a player who leaves
# the game is cleared and gets nothing more.
$script:chatPlayFrom = -1
# Copy n's [chat] lines so far, oldest first. The game rotates its log at 5 MB (nhllegacy_pN.1.log,
# .2.log) and a whole match fills it, so byte offsets don't last: these checks count lines instead.
function ChatLog([int]$n) {
    $d = Join-Path $ol "p$n"
    $text = foreach ($f in "nhllegacy_p$n.2.log", "nhllegacy_p$n.1.log", "nhllegacy_p$n.log") {
        try {
            $fs = [IO.File]::Open((Join-Path $d $f), "Open", "Read", "ReadWrite, Delete")
            try { (New-Object IO.StreamReader $fs).ReadToEnd() } finally { $fs.Dispose() }
        } catch { "" }
    }
    @(($text -join "`n") -split "`n" | Where-Object { $_.Contains("[chat]") })
}
function ChatCount([int]$n, [string]$pattern) { @(ChatLog $n | Where-Object { $_ -match $pattern }).Count }
# The copy's global room is closed: its last "[chat] match on" comes after its last "match over".
function ChatInMatch([int]$n) {
    $log = (ChatLog $n) -join "`n"
    $on = $log.LastIndexOf("[chat] match on"); $over = $log.LastIndexOf("[chat] match over")
    $on -ge 0 -and $on -gt $over
}
function ChatInPlay {
    foreach ($n in 1, 2) { Verdict "Player$n global chat room closed in play" (ChatInMatch $n) }
    $script:chatPlayFrom = ChatCount 2 "\[chat\] line from"
    Send 1 @("say chat check in play")
}
function ChatAfterMatch {
    if ($chatPlayFrom -ge 0) {
        Verdict "game chat in play: Player2 got Player1's line" ((ChatCount 2 "\[chat\] line from") -gt $chatPlayFrom)
        Verdict "Player1 sent nothing to the global room in play" ((ChatCount 1 "global line queued") -eq 0)
    }
    try { Until "both copies' global chat room open again (match over)" 120 { -not (ChatInMatch 1) -and -not (ChatInMatch 2) } }
    catch { }
    foreach ($n in 1, 2) {
        $why = [regex]::Matches(((ChatLog $n) -join "`n"), "\[chat\] match over \(([^)]*)\)") | Select-Object -Last 1
        Verdict "Player$n global chat room open after the match" (-not (ChatInMatch $n)) $(if ($why) { $why.Groups[1].Value })
    }
    $from = @{ 1 = (ChatCount 1 "\[chat\] line from"); 2 = (ChatCount 2 "\[chat\] line from") }
    Send 1 @("say chat check post-game")
    Send 2 @("say chat check post-game reply")
    $got = @{ 1 = $false; 2 = $false }
    for ($i = 0; $i -lt 40 -and -not ($got[1] -and $got[2]); $i++) {
        foreach ($n in 1, 2) { if ((ChatCount $n "\[chat\] line from") -gt $from[$n]) { $got[$n] = $true } }
        Pause 0.5
    }
    Verdict "post-game chat: Player2 got Player1's line" $got[2]
    Verdict "post-game chat: Player1 got Player2's line" $got[1]
    foreach ($n in 1, 2) { WindowShot $n "chat_postgame" }
    # Player2 leaves the post-game screens (A, as the observer walk does) until its game is gone.
    $offBefore = ChatCount 2 "no game: chat off|post-game room closed"
    $left = $false
    # An online shootout ends on its menu (Resume Shootout, Instant Replay, Help, Settings, Exit:
    # A only opens the replay, run chat-check-1209-so3): Exit, 3 down, and Yes on its prompt.
    $leave = if ($Shootout) { @("B", "wait 1500", "DOWN", "wait 600", "DOWN", "wait 600", "DOWN", "wait 600",
                                "shot p2_11_exit", "A", "wait 2500", "shot p2_12_confirm", "UP", "wait 600", "A") }
             else { @("A") }
    for ($i = 0; $i -lt 15 -and -not $left; $i++) {
        Send 2 $leave
        for ($j = 0; $j -lt $(if ($Shootout) { 24 } else { 8 }) -and -not $left; $j++) { Pause 0.5; $left = (ChatCount 2 "no game: chat off|post-game room closed") -gt $offBefore }
    }
    Verdict "Player2 left the game: its game chat closed and cleared" $left
    if ($left) {
        $from2 = ChatCount 2 "\[chat\] line from"
        Send 1 @("say chat check after Player2 left")
        Pause 8
        Verdict "Player2 got nothing from the game it left" ((ChatCount 2 "\[chat\] line from") -eq $from2)
        foreach ($n in 1, 2) { WindowShot $n "chat_after_leave" }
    }
}
# Slot b starts while the copies boot and the stand-in while the match loads (the copies only
# wait then), so the switch itself is just the redirect and the drain. (A stand-in started
# earlier would be first in Player2's game list.)
function PrepareSlots {
    StartHolder
    Until "slot b up" 90 { Has (Join-Path $test "blaze-b\blaze.log") "Zamboni3 rolling started" }
    Until "slot b's presence at the match server" 30 { $p = MatchSlots; $p -and $p.b -and $p.b.age -lt 10 }
}
function SwitchSlots {
    Set-Content -Encoding ascii (Join-Path $test "active-slot") "16768"
    New-Item -ItemType File (Join-Path $test "blaze\drain") -Force | Out-Null
    Until "slot a draining" 10 { Blaze "drain: started" }
    $script:switched = $clock.Elapsed.TotalSeconds
}
$switched = -1
# In a match the update notice shows in the scorebug's own drop-down message for 15 s once it
# changes (online/client/spectating/spectate_ui_assets.inc), and the game logs [native-notice]: capture it as it comes.
$noticeShot = @{}
function NoticeShots {
    foreach ($n in 1, 2) {
        if ($switched -ge 0 -and -not $noticeShot[$n] -and (Has (LogOf $n) "\[native-notice\] .*restart RinkSide")) {
            Start-Sleep -Seconds 2; WindowShot $n "notice"; $noticeShot[$n] = $true
            Say "Player$n's scorebug notice: update ready"
        }
    }
}
# Wait for the automatic sign-in handoff. A manual Continue here would open Play.
function WaitMainMenu([int[]]$who) {
    Until "main menu after sign-in" 45 {
        @($who | Where-Object { (LogFrom $_ 0) -notmatch "WelcomeBackScreen::_OnContinue[\s\S]*Flow menu change: true" }).Count -eq 0
    }
}
function ToRoom([int[]]$who) {
    $start = @{}
    foreach ($n in $who) { $start[$n] = LogSize $n }
    Go "direct room list" $who @("wait 1200", "Y") "\[asset-open\] \S*\\roomlistscreen\.big[\s\S]*onAnimateInComplete" 20
    foreach ($n in $who) {
        $route = ((LogFrom $n $start[$n]) -split 'roomlistscreen\.big',2)[0]
        if ([regex]::Matches($route, 'onKeyDown\(\)').Count -ne 1 -or $route -notmatch 'gLoadRoomListCb') {
            throw "Player$n did not open Lobby with a single Y event"
        }
    }
    Press $who "DOWN" "RoomListScreen\] localEventHandler_Navigating: keyCode = 40,"
    if ($SessionGrid) { Pause 0.5; WindowShot 2 "lobbies" }
    # Versus Lobby is the first room: back up (the DOWN proved the list takes input).
    if ($Versus) { Press $who "UP" "RoomListScreen\] localEventHandler_Navigating: keyCode = 38," }
    Go "in the room" $who @("shot p_04_rooms", "A") "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
}
# Presses $button on each copy until its log shows $handled (a press can come too early and be
# dropped), so a dropped press is retried instead of shifting every later one.
function Press([int[]]$who, [string]$button, [string]$handled) {
    foreach ($n in $who) {
        for ($try = 1; ; $try++) {
            $from = LogSize $n
            Send $n @($button)
            $end = $clock.Elapsed.TotalSeconds + 0.8
            while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom $n $from) -notmatch $handled) { Start-Sleep -Milliseconds 100 }
            if ((LogFrom $n $from) -match $handled) { break }
            if ($try -ge 10) { Shot "p_99_stuck"; Pause 2; throw "Player$n never took $button" }
        }
    }
}
# Both players leave the match from the pause menu.
function LeaveMatch {
    # The online pause menu: Resume Game, Exit; Exit asks "quit the current game?" (Yes, No: No highlighted).
    # The menu drops a press for a moment after it shows (nothing logs when one is taken): a
    # dropped DOWN makes the A resume the game, so then open it again.
    # A stoppage (whistle, replay) as a player pauses makes it the game's shared pause instead:
    # both copies get the full pause screen with a 30 s countdown (Handle_OnlineOverlay SHOW
    # "1|..."), which ends by itself (HIDE), and the online pause menu never opens (run
    # native-2). Then wait that pause out, at most 45 s, and leave again; a second one fails.
    $shared = "Handle_OnlineOverlay :: sAction = SHOW sData = 1\|"
    $menu = "\[asset-open\] \S*\\limitedpausemenu\.big[\s\S]*Flow menu change: true"
    for ($round = 1; ; $round++) {
        $leaveFrom = @{ 1 = (LogSize 1); 2 = (LogSize 2) }
        $sharedPause = { @(1, 2 | Where-Object { (LogFrom $_ $leaveFrom[$_]) -match $shared }).Count -gt 0 }
        foreach ($n in 1, 2) {
            for ($try = 1; -not (& $sharedPause); $try++) {
                Go "Player$n in the pause menu" $n @("START") "$menu|$shared"
                if (& $sharedPause) { break }
                $from = LogSize $n
                Send $n @("wait 1000", "shot p$($n)_pause", "DOWN", "wait 500", "A")
                $end = $clock.Elapsed.TotalSeconds + 4
                while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom $n $from) -notmatch "Flow popup change: true") { Pause 0.25 }
                if ((LogFrom $n $from) -match "Flow popup change: true") { Say "Player$n asked to quit"; break }
                if ($try -ge 3) { Shot "p_99_stuck"; Pause 2; throw "Player$n never reached the quit prompt" }
            }
        }
        if (-not (& $sharedPause)) { break }
        Say "a stoppage put both copies in the game's shared pause"
        if ($round -ge 2) { Shot "p_99_stuck"; Pause 2; throw "the shared pause came again during the leave" }
        Until "the shared pause ended on both copies" 45 {
            @(1, 2 | Where-Object { (LogFrom $_ $leaveFrom[$_]) -notmatch "$shared[\s\S]*Handle_OnlineOverlay :: sAction = HIDE" }).Count -eq 0
        }
        Pause 3
        Both @("shot p_17a_after_shared_pause")
    }
    Shot "p_17_quit"
    $script:roomsBefore = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count
    $script:leftFrom = LogSize 1
    Both @("wait 500", "UP", "wait 400", "A")
    Until "Blaze ended game $game (both left)" 30 { Blaze "drain: game $game \(.*\) done" }
    $script:leftOk = $true
}
# Leaving puts the players back in the lobby room they came from. Both confirm at once, so either
# may leave second and first get "You have lost your connection to the other player(s)" (OK): a
# popup on Player1 after its confirm is that one, and A clears it (run switch-rust-to-cs).
function BackToRoom {
    $script:popupCleared = $false
    Until "Player1 back in the room" 30 {
        if (-not $script:popupCleared -and (LogFrom 1 $leftFrom) -match "Flow popup change: true") {
            Say "Player1 left second: OK on the lost connection popup"
            Send 1 @("wait 500", "A"); $script:popupCleared = $true
        }
        @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count -gt $roomsBefore -and
            (LogFrom 1 $leftFrom) -match "\[asset-open\] \S*\\lobby\\room\.big[\s\S]*onAnimateInComplete"
    }
    Both @("shot p_18_left")
}
# Player3, the fresh copy: it boots now and waits at the title (no START) until it is to sign in.
$p3Started = $false
function HasProfile([int]$n) { [bool](Get-ChildItem (Join-Path $ol "p$n\user") -Recurse -Depth 4 -Filter "PROFILE*" -ErrorAction SilentlyContinue | Select-Object -First 1) }
function StartFresh {
    $api = "http://127.0.0.1:8470/api"
    try { Invoke-RestMethod "$api/register" -Method Post -ContentType "application/json" -TimeoutSec 10 -Body (@{ username = "Player3"; password = "online-test" } | ConvertTo-Json) | Out-Null } catch { }
    $token = (Invoke-RestMethod "$api/login" -Method Post -ContentType "application/json" -TimeoutSec 10 -Body (@{ username = "Player3"; password = "online-test" } | ConvertTo-Json)).token
    $dir3 = Join-Path $ol "p3"
    Remove-Item (Join-Path $dir3 "*.png"), (Join-Path $dir3 "nhllegacy_p3.log") -ErrorAction SilentlyContinue
    # Fast boot never ends for a profile still at the first-run prompts (STATUS known bugs).
    $fast = $env:NHL_FAST_BOOT
    if (-not (HasProfile 3)) { Remove-Item Env:NHL_FAST_BOOT -ErrorAction SilentlyContinue }
    & (Join-Path $PSScriptRoot "online_local.ps1") -GameRoot $GameRoot -Exe $Exe -Count 3 -Only 3 -DevPad -Accounts ",,$token" | Out-Null
    if ($fast) { $env:NHL_FAST_BOOT = $fast }
    $script:p3Started = $true
    Say "fresh copy Player3 started"
}
# After the match on the draining slot a (the stand-in keeps it running): Player1 goes back to the
# lobby and tries to create a session, the stand-in leaves and slot a exits, then a fresh copy
# signs in to slot b.
function AfterSwitch {
    $refusals = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: (createGame|resetDedicatedServer) refused" -ErrorAction SilentlyContinue).Count
    $rooms = if ($ToEnd) { @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count } else { $roomsBefore }
    if ($ToEnd) {
        # The post-game screens (Advance), then back out of the box score to the lobby room.
        $post = @(); foreach ($i in 1..5) { $post += @("A", "wait 4000", "shot p_11_a$i") }
        foreach ($i in 1..3) { $post += @("B", "wait 5000", "shot p_11_b$i") }
        Send 1 $post
        Pause 40
    } else { BackToRoom }
    $back = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: joinRoom" -ErrorAction SilentlyContinue).Count -gt $rooms
    Say "Player1 back in a lobby room: $back"
    WindowShot 1 "11_back"
    if ($gated) {   # Create Session, as before the match
        Go "Player1's create session screen" 1 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
        $from = LogSize 1
        Send 1 @("A")
    } else { Send 1 @("X", "wait 5000", "A", "wait 3000", "shot p_12_create") }
    $end = $clock.Elapsed.TotalSeconds + 30
    while ($clock.Elapsed.TotalSeconds -lt $end -and @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: (createGame|resetDedicatedServer) refused" -ErrorAction SilentlyContinue).Count -le $refusals) { Pause 0.5 }
    $script:refused = @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "Player1: (createGame|resetDedicatedServer) refused" -ErrorAction SilentlyContinue).Count -gt $refusals
    Say "Player1 new session refused on slot a: $refused"
    if ($gated) {   # the refusal's popup
        $end = $clock.Elapsed.TotalSeconds + 10
        while ($clock.Elapsed.TotalSeconds -lt $end -and (LogFrom 1 $from) -notmatch "Flow popup change: true") { Pause 0.25 }
        Pause 1.5
        Send 1 @("shot p_12_refused"); WindowShot 1 "12_refused"
    } else {
        Pause 4
        WindowShot 1 "12_refused"
        Pause 6
        Send 1 @("shot p_13_after_refusal"); WindowShot 1 "13_after_refusal"
    }
    # The other match on slot a ends: slot a exits.
    New-Item -ItemType File $release -Force | Out-Null
    $from = @{ 1 = (LogSize 1); 2 = (LogSize 2) }
    Until "slot a exited" 60 { $slotA.HasExited }
    $script:slotAExit = $slotA.ExitCode
    Say "slot a exit code $slotAExit ($((Select-String -Path (Join-Path $test 'blaze\blaze.log') -Pattern 'drain: exiting: .*' | Select-Object -Last 1).Matches[0].Value))"
    # What the players see once their server is gone (a popup), then the scorebug notices if the
    # game's 60 s poll (chat.cpp UpdateNotice) hasn't shown them yet.
    $end = $clock.Elapsed.TotalSeconds + 15
    while ($clock.Elapsed.TotalSeconds -lt $end -and @(1, 2 | Where-Object { (LogFrom $_ $from[$_]) -notmatch "Flow popup change: true" }).Count) { NoticeShots; Pause 0.25 }
    Pause 1.5
    foreach ($n in 1, 2) { Send $n @("shot p_14_slot_a_gone"); WindowShot $n "14_slot_a_gone" }
    $end = $switched + 80
    while ($clock.Elapsed.TotalSeconds -lt $end -and $noticeShot.Count -lt 2) { NoticeShots; Pause 0.5 }
    # The players close the game; the fresh copy signs in through the redirector.
    Get-CimInstance Win32_Process -Filter "Name='nhllegacy.exe'" | Where-Object { $_.CommandLine -like "*online-local\p[12]\user*" } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
    Say "Player1 and Player2 closed"
    if (-not $p3Started) { StartFresh }
    $dir3 = Join-Path $ol "p3"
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
    if ($gated) {
        WaitMainMenu 3
        Send 3 @("shot p_16_fresh_main")
        Pause 1
    } else {
        Send 3 @("wait 8000", "shot p_16_fresh_main")
        Pause 15
    }
    WindowShot 3 "16_fresh_main"
    $script:freshOk = (Has $b "Player3: logged in") -and -not (Has (Join-Path $test "blaze\blaze.log") "Player3")
    Say "fresh copy on slot b only: $freshOk; slot a exit code: $slotAExit"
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
            Write-Host "[otp-match] waiting for $Lock"; Start-Sleep -Seconds 15
        }
    }
}
$clock = [Diagnostics.Stopwatch]::StartNew()
$ok = $false
$argText = ($PSBoundParameters.GetEnumerator() | ForEach-Object { "-$($_.Key) $($_.Value)" }) -join " "
Set-Content -Path $summary -Value ("otp_match.ps1 {0} at {1:yyyy-MM-dd HH:mm:ss}, exe {2}" -f $argText, (Get-Date), $Exe)
try {
    foreach ($n in 1, 2, 3) {
        # The game appends to its log: an old one would fool Draws and the "mark done" wait.
        Remove-Item (Join-Path $ol "p$n\*.png"), (Join-Path $ol "p$n\probe_*.*"),
            (Join-Path $ol "p$n\nhllegacy_p$n.log") -ErrorAction SilentlyContinue
    }
    # Three copies uncapped want ~5 cores each; 60 fps leaves this PC's CPU to the sims.
    # The launcher's setting is untouched. -Env NHL_FPS_CAP=-1 runs uncapped.
    $env:NHL_FPS_CAP = "60"
    $env:NHL_TEST_LIGHT = "1"   # lighter copies (tools\e2e\online_local.ps1); -Env NHL_TEST_LIGHT=0 for full speed
    if ($HandsOn -gt 0) { $env:NHL_DEV_PAD_REAL = "1"; $env:NHL_INPUT_FOCUS = "1" }   # a person plays one copy
    # The menu gates read the front end's trace. Fast boot (~12 s less to the title) only when
    # every copy's profile is past the first-run prompts (it never ends before them).
    # The welcome and room gates wait for [asset-open] lines too: set here, not left to the shell.
    if ($PointerMenu -or $CustomLobby) { $env:NHL_TILE_TRACE = "1"; $env:NHL_DEV_PAD_KBM = "1"; $env:NHL_MENU_KBM_LOG = "1" }
    if ($gatedMenu) { $env:NHL_APT_TRACE = "1"; $env:NHL_LOG_ASSET_OPENS = "1"; $env:NHL_FULLSCREEN_MENU = "1" }   # the RinkSide menu is opt-in
    if (-not $Observer -and @($copies | Where-Object { -not (HasProfile $_) }).Count -eq 0) { $env:NHL_FAST_BOOT = "4" }
    # The update notice: the game asks every 60 s unless told otherwise (chat.cpp).
    if ($SwitchAt -ge 0) { $env:NHL_UPDATE_POLL_S = "5" }
    foreach ($kv in ($Env -split "," | Where-Object { $_ })) {
        $k, $v = $kv -split "=", 2
        Set-Item -Path "Env:$k" -Value $v
    }
    if ($Direct) { $env:NHL_DIRECT = "force" }
    if ($PeerTunnel) { $env:NHL_DIRECT = "0" }
    if ($DirectCut -ge 0) { $env:NHL_DIRECT_CUT_AFTER = "$DirectCut" }
    # Blaze (and the relays in its process) take observers with this key (Program.InitConfig).
    if ($Observer -or $watch) { $env:NHL_DEDICATED_OBSERVER_KEY = $obsKey }
    # Blaze's attribute alone leaves the game clock at 20 minutes a period: every copy also caps it.
    if ($PeriodMinutes -gt 0) { $env:NHL_TEST_PERIOD_LENGTH = "$PeriodMinutes"; $env:NHL_TEST_PERIOD_SECONDS = "$(60 * $PeriodMinutes)" }
    # The match server's watcher lists and Watch button use Blaze's API with the same key.
    if ($watch) { $env:RINKSIDE_BLAZE_API = "http://127.0.0.1:8082/nhl14"; $env:RINKSIDE_OBSERVER_KEY = $obsKey }
    & (Join-Path $PSScriptRoot "online_test.ps1") -Otp -VersusRelay:($Versus -and -not $PeerTunnel) -Tunnel:$Tunnel -Count $copies.Count -Exe $Exe -GameRoot $GameRoot -Slots:$Slots -Database $Database -BlazeApi:$BlazeApi | Out-Null
    Say "started"
    if ($JoinerInvite) {   # Player2 and Player3 friends (a request each way makes them friends)
        $api = "http://127.0.0.1:8470"
        foreach ($pair in @(@("Player2", "Player3"), @("Player3", "Player2"))) {
            $token = (Invoke-RestMethod "$api/api/login" -Method Post -ContentType "application/json" -Body (@{ username = $pair[0]; password = "online-test" } | ConvertTo-Json)).token
            $r = Invoke-RestMethod "$api/api/friends" -Method Post -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body (@{ username = $pair[1] } | ConvertTo-Json)
            Say "$($pair[0]) befriends $($pair[1]): $($r.status)"
        }
    }
    # Slot b on slot a's database, as two slots share one on a server.
    if ($SwitchAt -ge 0) { & (Join-Path $PSScriptRoot "online_test.ps1") -StartSlot b -Otp -VersusRelay:$Versus -Database $Database | Out-Null }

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
    # Fixed waits for -ClassicMenu. The direct Lobby command works on either layout.
    $toRoom = @("wait 8000", "shot p_03_main", "Y", "wait 5000", "shot p_04_rooms",
                "DOWN", "wait 1500", "A", "wait 6000")
    if ($Versus) {
        # The menus since the revamp have no Versus Lobby: Play > Online (3 down) > Online Versus
        # Play (1 down), Ranked Quick Match is the selected tile (tools\e2e\versus_afk_queue.ps1).
        # Held presses with time between them: a tap during a menu transition is dropped.
        Until "both signed in" 120 { (Blaze "Player1: logged in") -and (Blaze "Player2: logged in") }
        WaitMainMenu 1, 2
        $toVersus = @("wait 3000", "A 150", "wait 2500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500",
                      "A 150", "wait 2500", "DOWN 150", "wait 1500", "A 150")
        if ($Shootout) {   # Online Shootout: 3 down from GM Connected (Online Versus Play is 1 down)
            $toVersus = $toVersus[0..10] + @("DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "DOWN 150", "wait 1500", "A 150")
        }
        Go "both at Online Versus Play" 1, 2 $toVersus "\[asset-open\] \S*\\matchmakingscreen\.big[\s\S]*onAnimateInComplete" 50
        Pause 4
        Shot "p_04_versus"
        Send 1 @("A")
        Until "Player1 searching" 20 { Blaze "Player1: searching" }
        Send 2 @("A")
        Until "matched" 40 { Blaze "match: Player[12] \(host\) vs Player[12]|Player[12] joins open game" }
        if ($Direct) { Until "Blaze chose peer hosted (direct probe)" 15 { Blaze "match: Player[12] vs Player[12]: direct .* -> peer hosted" } }
        # Select Teams, Select Jerseys: Advance (A) on both until both load the match.
        $from = @{ 1 = (LogSize 1); 2 = (LogSize 2) }
        $loading = { @(1, 2 | Where-Object { (LogFrom $_ $from[$_]) -notmatch "\[asset-open\] \S*\\loadingscreenhub\.big" }).Count -eq 0 }
        Pause 8
        Shot "p_06_teams"
        for ($try = 1; -not (& $loading); $try++) {
            if ($try -gt 30) { Shot "p_99_stuck"; Pause 2; throw "never left team select" }
            if ($try % 5 -eq 3) { Shot "p_07_select$try" }
            foreach ($n in 1, 2) { if ((LogFrom $n $from[$n]) -notmatch "\[asset-open\] \S*\\loadingscreenhub\.big") { Send $n @("A 150") } }
            Pause 3
        }
    } elseif ($gatedMenu) {
        Until "both signed in" 120 { (Blaze "Player1: logged in") -and (Blaze "Player2: logged in") }
        WaitMainMenu 1, 2
        Send 1 @("shot p_03_main"); Send 2 @("shot p_03_main")
        InviteKey "main_menu" $false
        if ($JoinerInvite -or $SessionGrid) {
            WaitMainMenu 3
        }
        if ($PointerMenu) {
            Pause 1
            WindowShot 1 "main"
            LobbyInput 1 498 506
            Pause 1
            WindowShot 1 "branch"
            if ((LogFrom 1 0) -notmatch "main menu callback: screenName=TXT_COMMUNITY") { throw "wrong menu tile" }
            Send 1 @("B")
            Pause 1
            LobbyInput 1 232 513
            Send 2 @("Y")
            Until "room lists" 10 { (LogFrom 1 0) -match "RSgrid:row" -and (LogFrom 2 0) -match "RSgrid:row" }
            Pause 1
            foreach ($n in 1,2) { LobbyInput $n 330 330 }
            Until "room browsers" 10 { (LogFrom 1 0) -match "RSgrid:open" -and (LogFrom 2 0) -match "RSgrid:open" }
            Until "both grids painted" 7 { (LogFrom 1 0) -match "RSgrid:end" -and (LogFrom 2 0) -match "RSgrid:end" }
            WindowShot 1 "browser"
            LobbyInput 1 125 665
            Until "session settings" 10 { (LogFrom 1 0) -match "createsessionscreen.big" }
            Pause 2
            WindowShot 1 "settings"
            LobbyInput 1 700 255
            Pause 1
            WindowShot 1 "setting_change"
            LobbyInput 1 480 255
            Pause 1
            LobbyInput 1 126 651
            Until "visible session" 15 { (LogFrom 2 0) -match "RSgrid:game " }
            Pause 1
            LobbyInput 2 215 236
            Pause 2
            WindowShot 2 "confirm"
            LobbyInput 2 400 345
            Until "side select" 20 { (LogFrom 2 0) -match "nhlsideselectscreen.big" }
            Pause 4
            LobbyInput 2 704 677
            Until "invite picker by mouse" 5 { (LogFrom 2 0) -match "\[online\] invite friends" }
            Pause 1
            WindowShot 2 "invites"
            Send 2 @("B 250")
            Pause 1
            LobbyInput 2 965 412
            Pause 1
            WindowShot 2 "side"
            LobbyInput 2 965 466
            Pause 1
            WindowShot 2 "position"
            LobbyInput 2 964 465
            Pause 1
            WindowShot 2 "ready"
            Until "clicked position ready" 5 { (LogFrom 2 0) -match "RSgrid:\?enter[\s\S]*RSgrid:\?position[\s\S]*RequestReady_Async" }
            LobbyInput 2 963 205
            Pause 1
            WindowShot 2 "teams"
            LobbyInput 2 953 480
            Pause 1
            WindowShot 2 "new_team"
            Send 2 @("B")
            Pause 2
            LobbyInput 2 724 320
            Pause 1
            WindowShot 2 "jerseys"
            LobbyInput 2 946 480
            Pause 1
            WindowShot 2 "new_jersey"
            Send 2 @("B")
            Pause 2
            Until "team and uniform selectors" 5 { (LogFrom 2 0) -match "_SelectTeam[\s\S]*_SelectUniform" }
            LobbyInput 2 836 51
            Until "settings by mouse" 5 { (LogFrom 2 0) -match "controller settings open" }
            LobbyInput 2 0 0 -virtualKey 34
            Until "graphics by Page Down" 5 { (LogFrom 2 0) -match "\[overlay\] page 0" }
            WindowShot 2 "graphics"
            Send 2 @("B 250")
            $ok = $true
            Say "done (pointer)"
            return
        }
        if ($CustomLobby) {
            Go "list" 1 @("wait 1200","Y") "roomlistscreen\.big[\s\S]*onAnimateInComplete" 20
            Go "create" 1 @("wait 1000","Y") "RSgrid:create" 12
            Pause 1
            WindowShot 1 "create"
            Send 1 @("A","wait 220","A","wait 220","A","START","wait 220","RIGHT","wait 220","A","wait 220","A","wait 220","A","wait 600","START")
            Pause 3
            WindowShot 1 "submitted"
            Until "custom room" 12 { (Blaze "Player1: createRoom") -and (LogFrom 1 0) -match "RSgrid:open" }
            Pause 1
            WindowShot 1 "host"
            Go "list" 2 @("wait 1200","Y") "roomlistscreen\.big[\s\S]*onAnimateInComplete" 20
            Pause 2
            WindowShot 2 "custom"
            LobbyInput 2 323 260
            Until "password" 7 { (LogFrom 2 0) -match "RSgrid:password" }
            LobbyInput 2 0 0 "bbb"
            Pause 1
            WindowShot 2 "password"
            LobbyInput 2 325 523
            Until "joined custom lobby" 15 { (Blaze '"aaa": Player2 joined') -and (LogFrom 2 0) -match "RSgrid:open" }
            Pause 1
            WindowShot 2 "joined"
            $ok = $true
            Say "done"
            return
        }
        if ($SessionGrid) { ToRoom 1, 2, 3 } else { ToRoom 1, 2 }
        Until "both in the room (Blaze)" 10 { (Blaze "Player1: joinRoom") -and (Blaze "Player2: joinRoom") }
        InviteKey "room" $false
        WindowShot 2 "empty_sessions"
        Go "Player1's create session screen" 1 @("shot p_05_room", "X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
        Send 1 @("A")                  # Create Session (defaults: Unranked)
    } else {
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
    }
    if (-not $Versus) {
    Until "session created" 30 { Blaze "Player1: (createGame|resetDedicatedServer)" }
    Shot "p_05b_created"
    if ($SessionGrid) {
        Go "second host in session settings" 3 @("X") "\[asset-open\] \S*\\createsessionscreen\.big[\s\S]*onAnimateInComplete"
        Until "first session visible" 10 { (LogFrom 2 0) -match "RSgrid:game [0-9]+ 5v5 1 12" }
        Pause 1
        WindowShot 2 "one_session"
        foreach ($i in 1..6) { Send 3 @("DOWN"); Pause 0.5 }
        Send 3 @("RIGHT","wait 750","A")
        Until "two formats in one snapshot" 15 {
            $events = ((LogFrom 2 0) -split "\r?\n" | Where-Object { $_ -match "RSgrid:" }) -join " "
            $events -match 'RSgrid:game \d+ 5v5 1 12 (?:(?!RSgrid:).)*RSgrid:game \d+ 3v3 1 8'
        }
        Send 2 @("RIGHT")
        Until "grid moved right" 5 { (LogFrom 2 0) -match "RSgrid:\?RIGHT" }
    }
    # Classic menu still opens the member action list. Versus
    # joins about 16 s after creation, as the old script did. Some Versus joins end in
    # "This game session is no longer available" at either delay, with the old script too.
    $settle = if ($Versus) { 9000 } else { 2000 }
    if ($gatedMenu) {
        Until "open session in Player2's browser" 12 { (LogFrom 2 0) -match "RSgrid:game [0-9]+ (3v3|5v5) " }
        Pause 1
        WindowShot 2 "sessions"
        Go "Player2's join prompt" 2 @("A") "Flow popup change: true"
        WindowShot 2 "join_session"
        Send 2 @("A")
    } else { Send 2 @("wait $settle", "A", "wait 3000", "A", "wait 3000", "A") }
    Until "joined" 30 { Blaze "Player2: connection to Player2 CONNECTED" }
    if ($SessionGrid) {
        Until "joined the selected 3v3 session" 25 {
            (LogFrom 2 0) -match "Skaters '3'[\s\S]*nhlsideselectscreen\.big[\s\S]*onAnimateInComplete"
        }
        if ((LogFrom 2 0) -match "actionpopup\.big") { throw "Opened a member menu" }
        Pause 1
        WindowShot 2 "joined_three"
        $ok = $true; Say "done (session browser)"; return
    }
    if ($Observer -and $ObserverJoinAt -lt 0) {
        StartObserver
        # It boots and signs in first (~85 s): the players wait at side select so it joins
        # before the match, as "from the start" means (a join after the start is -ObserverJoinAt).
        Until "the observer joined" 180 { Blaze "observer @Observer1 joined in slot" }
    }
    # Sides, Set Ready, then Starting Lineups (Versus: Select Jerseys): Advance.
    if ($gated) {
        # Each takes a side (A on it); once both copies heard both picks, Set Ready below.
        Until "both at side select" 30 { @(1, 2 | Where-Object { (LogFrom $_ 0) -notmatch "\[asset-open\] \S*\\nhlsideselectscreen\.big[\s\S]*onAnimateInComplete" }).Count -eq 0 }
        if ($FormatSwitch) {
            Pause 2
            Send 1 @("LEFT"); Send 2 @("RIGHT", "wait 700", "A")
            Until "guest ready" 6 { (LogFrom 2 0) -match "RequestReady_Async" }
            Pause 2
            WindowShot 1 "five"
            Send 2 @("format 3")
            Until "guest refused" 5 { (LogFrom 2 0) -match "format 3 queued=false" }
            Send 1 @("START 250")
            Until "settings opened from controller" 5 { (LogFrom 1 0) -match "controller settings open" }
            Pause 1
            WindowShot 1 "settings"
            Send 1 @("RB 250")
            Until "graphics page" 5 { (LogFrom 1 0) -match "\[overlay\] page 0" }
            Send 1 @("B 250","wait 700","BACK 250","wait 500","LEFT 250")
            Until "lobby setup" 5 { (LogFrom 1 0) -match "lobby setup open" }
            Pause 1
            WindowShot 1 "setup"
            Send 1 @("A 250")
            Until "both on 3v3" 8 { @(1,2 | Where-Object { (LogFrom $_ 0) -notmatch "Skaters '3'" }).Count -eq 0 }
            Until "both back in the middle" 5 { @(1,2 | Where-Object { (LogFrom $_ 0) -notmatch "RequestGroup_Async: group = -1" }).Count -eq 0 }
            Pause 2
            WindowShot 1 "three"; WindowShot 2 "three"
            $rejoin = LogSize 2
            Send 1 @("RIGHT"); Send 2 @("LEFT","wait 700","A")
            Until "guest ready again on opposite team" 5 { (LogFrom 2 $rejoin) -match "RequestReady_Async" }
            Pause 2
            WindowShot 1 "picked"
            $offset = @{ 1 = (LogSize 1); 2 = (LogSize 2) }
            Send 1 @("BACK 250", "wait 500", "RIGHT 250", "wait 400", "A 250")
            Until "both back on 5v5" 8 { @(1,2 | Where-Object { (LogFrom $_ $offset[$_]) -notmatch "Skaters '5'" }).Count -eq 0 }
            Pause 2
            foreach ($n in 1,2) {
                if ((LogFrom $n $offset[$n]) -match "RequestGroup_Async: group = -1") { throw "Player$n lost its pick on expansion" }
            }
            WindowShot 1 "expanded"; WindowShot 2 "expanded"
            $ok = $true; Say "done (format switch)"; return
        }
        InviteKey "side_select" $true
        if ($JoinerInvite) {
            $f2 = LogSize 2; $f3 = LogSize 3
            Send 2 @("LS 300")
            Until "Player2's invite list" 10 { (LogFrom 2 $f2) -match "\[online\] invite friends" }
            Pause 3   # the friends load
            Send 2 @("shot p_ji_list", "A 300")
            $sent = $true
            try { Until "Player2's invite delivered" 15 { (LogFrom 2 $f2) -match "\[online\] invite to [0-9A-F]+: delivered" } } catch { $sent = $false; Say "$_" }
            Verdict "the joiner (Player2) invites Player3 from side select" $sent ((LogFrom 2 $f2) -split "`n" | Where-Object { $_ -match "\[online\] invite to" } | Select-Object -First 1)
            Send 2 @("wait 1000", "B")   # close the list
            $joined = $false
            if ($sent) {
                Until "Player3 got the invite" 15 { (LogFrom 3 $f3) -match "\[online\] Player2 invited you" }
                Pause 1
                WindowShot 3 "incoming_invite"
                Send 3 @("shot p_ji_invite", "accept")
                try { Until "Player3 at side select" 60 { (LogFrom 3 $f3) -match "\[asset-open\] \S*\\nhlsideselectscreen\.big[\s\S]*onAnimateInComplete" }; $joined = $true } catch { Say "$_" }
                Pause 3; Both @("shot p_ji_after"); Send 3 @("shot p_ji_after"); Pause 2
            }
            Verdict "Player3 joins the session from the joiner's invite" $joined
            $ok = $true; Say "done (joiner invite)"; return
        }
        $from = @{ 1 = (LogSize 1); 2 = (LogSize 2) }
        Send 1 @("shot p_06_sides", "LEFT", "wait 800", "A"); Send 2 @("shot p_06_sides", "RIGHT", "wait 800", "A")
        Until "sides picked" 20 { @(1, 2 | Where-Object { -not ((LogFrom $_ $from[$_]) -match "Player1, key = _GI" -and (LogFrom $_ $from[$_]) -match "Player2, key = _GI") }).Count -eq 0 }
    } else {
        $sides = @("wait 5000", "shot p_06_sides", "PAD", "wait 2500", "A", "wait 5000", "shot p_07_lineups", "A",
            "wait 4000", "mark lineups")
        Send 1 ($sides -replace "^PAD$", "LEFT"); Send 2 ($sides -replace "^PAD$", "RIGHT")
        Until "past the lineups" 40 { (Marked 1 "lineups") -and (Marked 2 "lineups") }
    }
    # Position Lock: Set Ready (position: Any). The server moves both copies off the lineups
    # together, sometimes after the press, so press again (both at once: neither was ready)
    # until the server starts the game.
    for ($try = 1; -not (Blaze "advanceGameState"); $try++) {
        if ($try -gt 6) { Shot "p_99_stuck"; Pause 2; throw "never left the lobby" }
        Shot "p_08_poslock$try"
        Both @("A")
        for ($i = 0; $i -lt 12 -and -not (Blaze "advanceGameState"); $i++) { Pause 0.5 }
    }
    }   # not -Versus
    if ($InviteKeyCheck) {
        Until "Player1's loading screen" 60 { (LogFrom 1 0) -match "\[asset-open\] \S*\\loadingscreenhub\.big" }
        InviteKey "loading" $false
    }
    if ($SwitchAt -ge 0) { PrepareSlots }
    if ($Shootout -or $Direct -or $PeerTunnel) {
        # A peer-hosted match has no game server to say "done loading" or "play started". A shootout
        # keeps this gate either way (it was peer hosted before every mode went on a game server).
        # Each copy is in play once the game presents gameplay frames after its loading screen.
        Until "both in the shootout" 150 {
            @(1, 2 | Where-Object { (LogFrom $_ 0) -notmatch "loadingscreenhub\.big[\s\S]*\[frame-pacing\] game present interval 1" }).Count -eq 0
        }
    } else {
    Until "loaded" 90 { Blaze "All players are done loading" }
    # The intro: skip it until the puck drops.
    $script:skip = -9
    Until "play started" 60 {
        if ($clock.Elapsed.TotalSeconds - $script:skip -ge 2) { Both @("A"); $script:skip = $clock.Elapsed.TotalSeconds }
        Blaze "game \d+: play started"
    }
    }
    Shot "p_09_play"
    if ($Slots) {   # slot a's process, for its exit code
        $slotA = Get-Process -Id ([int](Get-Content (Join-Path $test "blaze\blaze.pid"))); $null = $slotA.Handle
    }
    $what = if ($ToEnd) { "to the end, at most $Seconds s" } elseif ($SwitchAt -ge 0) { "$SwitchAt s, then $Seconds s after the switch" } else { "$Seconds s" }
    Say "on the ice: playing $what"
    # Each copy skates its player around (different patterns, so the inputs differ).
    $moves = @{ 1 = @("LX 24000 1500", "LY 24000 1500", "A", "LX -24000 1500", "LY -24000 1500", "X")
                2 = @("LY -24000 1200", "LX -24000 1800", "X", "LY 24000 1200", "LX 24000 1800", "A") }
    if ($ToEnd -or $SwitchAt -ge 0) {
        # 8 s of moves at a time, so little is left queued when the match ends (or the players
        # leave); the A presses take the intermissions too.
        $script:sentAt = -99; $script:chunk = 0
        $playStart = $clock.Elapsed.TotalSeconds
        $game = [regex]::Match((Get-Content (Join-Path $test "blaze\blaze.log") -Raw), "game (\d+): play started").Groups[1].Value
        $end = if ($ToEnd) { "the match's end (both reports in)" } else { "$Seconds s of play after the switch" }
        Until $end ($(if ($ToEnd) { $Seconds } else { $SwitchAt + $Seconds }) + 30) {
            NoticeShots
            $after = if ($switched -ge 0) { $clock.Elapsed.TotalSeconds - $switched } else { -1 }
            # Without -ToEnd no chunk may run past the leave (the pause menu would get its presses).
            if ($clock.Elapsed.TotalSeconds - $sentAt -ge 8 -and ($ToEnd -or $switched -lt 0 -or $after + 8 -le $Seconds)) {
                # Every other chunk (8 s too) skates straight up and shoots: a tied match goes to
                # a shootout, and the shooter at centre ice never moves on the patterns above
                # (run chat-check-1209-vs4 stalled there). One attempt pattern missed every round
                # (vs6: sudden death without end), so they vary: shot from the slot, deke right,
                # deke left; a pull-back-then-forward slap shot in two (the plain flick never shot in vs7).
                $attempts = @(@("LY 32767 1500", "RY -32767 400", "RY 32767 200", "wait 5900"),
                              @("LY 32767 2000", "LX 32767 400", "RY -32767 400", "RY 32767 200", "wait 5000"),
                              @("LY 32767 2000", "LX -32767 400", "RY 32767 250", "wait 5350"))
                foreach ($n in 1, 2) {
                    $chunkMoves = if ($ToEnd -and $chunk % 2 -eq 1) { $attempts[(($chunk - 1) / 2 + $n) % 3] }
                                  else { $moves[$n] + @("wait 1760") }
                    if ($n -eq $HandsOn) { continue }   # a person plays this copy
                    Send $n ($chunkMoves + $(if ($chunk % 8 -eq 7) { @("shot p$($n)_play_$chunk") } else { @() }))
                }
                $script:sentAt = $clock.Elapsed.TotalSeconds; $script:chunk++
            }
            if ($ChatCheck -and $chatPlayFrom -lt 0 -and $clock.Elapsed.TotalSeconds - $playStart -ge 20) { ChatInPlay }
            if ($SwitchAt -ge 0 -and $switched -lt 0 -and $clock.Elapsed.TotalSeconds - $playStart -ge $SwitchAt) {
                SwitchSlots
                if (-not $ToEnd) { StartFresh }
            }
            if ($ToEnd) {
                @(Select-String -Path (Join-Path $test "blaze\blaze.log") -Pattern "submitGameReport \[" -ErrorAction SilentlyContinue |
                    Where-Object { $_.Line -like "*<- req*" }).Count -ge 2
            } else { $after -ge $Seconds -and $clock.Elapsed.TotalSeconds - $sentAt -ge 8 }
        }
        if ($ToEnd) {
            Pause 10   # the last moves queued run out
            Shot "p_10_end"
            foreach ($n in 1, 2) { WindowShot $n "10_end" }
            if ($ChatCheck) { ChatAfterMatch }
            for ($i = 1; $i -le $PostGame; $i++) {
                # The window capture first (it has the overlay, e.g. the post-match level card), then
                # the pad's shot (the game's own frame) and A.
                foreach ($n in 1, 2) { WindowShot $n "post_$i" }
                foreach ($n in 1, 2) { Send $n @("shot p$($n)_post_$i", "A") }
                Pause 4
            }
        } else { LeaveMatch }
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
    if ($Leave) { LeaveMatch }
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
    # Games and servers are down: free the lock before anything below can fail.
    if ($Lock) { Remove-Item $Lock -ErrorAction SilentlyContinue }
    foreach ($n in 1, 2, 3) {
        if ($n -eq 3 -and -not ($obsStarted -or $watch -or $SwitchAt -ge 0 -or $JoinerInvite -or $SessionGrid)) { continue }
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
    $digests = @(1..3 | ForEach-Object { Get-ChildItem $Out -Filter "p$($_)_probe_digest_*.csv" -ErrorAction SilentlyContinue | Select-Object -First 1 })
    if ($obsStarted -and @($digests | Where-Object { $_ }).Count -eq 3) {
        $compare = Join-Path $repo "tools\analysis\digest_compare.py"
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
    if (($ToEnd -or $SwitchAt -ge 0) -and $digests[0] -and $digests[1]) {
        py (Join-Path $repo "tools\analysis\digest_compare.py") $digests[0].FullName $digests[1].FullName | Set-Content (Join-Path $Out "digest_p1_p2.txt")
        $digestText = Get-Content (Join-Path $Out "digest_p1_p2.txt")
        $first = $digestText | Select-String -Pattern "first differing tick|identical on every" | Select-Object -First 1
        Say "digests p1_p2: $(if ($first) { $first.Line } else { 'no common ticks' })"
        # Identical from kickoff on: no differing tick at or after it (digest_compare counts them all,
        # a run that began before kickoff and the runs past the 40 it prints included).
        $fromKick = $digestText | Select-String -Pattern "differing ticks from kickoff: (\d+)" | Select-Object -First 1
        $digestOk = [bool]($digestText -match "identical on every") -or ($fromKick -and [int]$fromKick.Matches[0].Groups[1].Value -eq 0)
        Verdict "digests p1/p2 identical from kickoff (digest_p1_p2.txt)" $digestOk $(if ($first) { $first.Line })
        # One copy (the session's host) logs the counts; a copy out of step logs it at once.
        $syncLines = @(); $behind = 0
        foreach ($n in 1, 2) {
            $last = Select-String -Path (Join-Path $Out "nhllegacy_p$n.log") -Pattern "\[sync-check\] \d+ records.*" -ErrorAction SilentlyContinue | Select-Object -Last 1
            Say "Player$n $(if ($last) { $last.Matches[0].Value } else { 'no [sync-check] count line' })"
            if ($last) { $syncLines += "Player$n $($last.Matches[0].Value)" }
            $behind += @(Select-String -Path (Join-Path $Out "nhllegacy_p$n.log") -Pattern "\[sync-check\] record .*out of step" -ErrorAction SilentlyContinue).Count
        }
        Verdict "[sync-check] ran, nothing differed or out of step" ($syncLines.Count -and -not ($syncLines -notmatch " 0 differed") -and $behind -eq 0) "$($syncLines -join '; '); $behind out of step"
    }
    # Every Team Play run: the copies built the same teams ([match-roster], online/client/diagnostics/desync_trace.cpp:
    # each team's players by name, a '*' on a human's own; prod 2026-12-16 games 8541/8542 split at the
    # opening faceoff with different CPU players) and no copy fell out of step.
    if (-not $Versus) {
        $rosters = @{}
        foreach ($n in 1, 2) {
            $lines = @(Select-String -Path (Join-Path $Out "nhllegacy_p$n.log") -Pattern "\[match-roster\] game id \d+ slot \d+ (team \d+:.*)" -ErrorAction SilentlyContinue |
                       ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -Last 2)
            $rosters[$n] = $lines -join "`n"
        }
        $same = $rosters[1] -and $rosters[1] -eq $rosters[2]
        $detail = if (-not $rosters[1] -or -not $rosters[2]) { "a copy logged no [match-roster]" }
                  elseif (-not $same) { "Player1 " + ($rosters[1] -replace "`n", " | ").Substring(0, [Math]::Min(160, $rosters[1].Length)) + " ... Player2 " + ($rosters[2] -replace "`n", " | ").Substring(0, [Math]::Min(160, $rosters[2].Length)) }
        Verdict "both copies built the same teams ([match-roster])" $same $detail
        $outOfStep = 0
        foreach ($n in 1, 2) {
            $outOfStep += @(Select-String -Path (Join-Path $Out "nhllegacy_p$n.log") -Pattern "\[sync-check\] record .*out of step|\[sync-vote\].*out of step" -ErrorAction SilentlyContinue).Count
        }
        Verdict "no copy out of step ([sync-check] / [sync-vote])" ($outOfStep -eq 0) "$outOfStep line(s)"
    }
    if ($holder -and -not $holder.HasExited) { Stop-Process -Id $holder.Id -Force -ErrorAction SilentlyContinue }
    if ($SwitchAt -ge 0) {
        Verdict "switch mid-match (slot b up, redirect, slot a draining)" ($switched -ge 0) $(if ($switched -ge 0) { "at $([int]$switched) s, $([int]($switched - $playStart)) s into play" })
        foreach ($n in 1, 2) { Verdict "Player$n scorebug notice" ([bool]$noticeShot[$n]) "shots\p$($n)_win_notice.png" }
        if (-not $ToEnd) { Verdict "both left the match, Blaze ended game $game" $leftOk }
        Verdict "Player1 refused a new session on draining slot a" ([bool]$refused) "shots\p1_win_12_refused.png"
        # The refusal's popup says so (online/client/network/version_refusal.cpp), not the outage text.
        $versionText = "Client version and server version out of sync, please update your game."
        $popup = Select-String -Path (Join-Path $Out "nhllegacy_p1.log") -SimpleMatch "[stdPopup] showBasic: msg = $versionText" -ErrorAction SilentlyContinue | Select-Object -First 1
        Verdict "Player1's refusal popup: version out of sync" ([bool]$popup) $(if ($popup) { "nhllegacy_p1.log" } else { "no showBasic line with the text" })
        Verdict "slot a exited 0 once the stand-in left" ($slotAExit -eq 0) "exit code $slotAExit"
        Verdict "fresh Player3 signed in to slot b only" ([bool]$freshOk) "shots\p3_win_16_fresh_main.png"
    }
    if ($Versus) {
        # Every online mode plays on a game server unless the direct probe chose peer hosted (-Direct)
        # or Blaze has them off (-PeerTunnel): the game's own NTOP in the setup Blaze sent.
        $want = if ($Direct -or $PeerTunnel) { "CLIENT_SERVER_PEER_HOSTED" } else { "CLIENT_SERVER_DEDICATED" }
        $got = GameTopology (Join-Path $Out "blaze.log")
        $asked = Select-String -Path (Join-Path $Out "blaze.log") -Pattern "topology asked .*" -ErrorAction SilentlyContinue | Select-Object -First 1
        Verdict "the game's topology is $want" ($got -eq $want) "$(if ($got) { $got } else { 'no topology line' }); $(if ($asked) { $asked.Matches[0].Value })"
    }
    if ($Direct) {
        Verdict "Blaze chose peer hosted from the direct probe" ([bool](Select-String -Path (Join-Path $Out "blaze.log") -Pattern "match: Player[12] vs Player[12]: direct .* -> peer hosted" -ErrorAction SilentlyContinue))
        foreach ($n in 1, 2) {
            $log = Join-Path $Out "nhllegacy_p$n.log"
            Verdict "Player$n sent game traffic direct" ([bool](Select-String -Path $log -Pattern "\[direct\] .*: game traffic direct" -ErrorAction SilentlyContinue))
            if ($DirectCut -ge 0) {
                Verdict "Player$n went back through the tunnel after the cut" ([bool](Select-String -Path $log -Pattern "\[direct\] .*: game traffic back through the tunnel" -ErrorAction SilentlyContinue))
            }
        }
    }
    Verdict "run completed" $ok
    Say "stopped; results in $Out"
    $pass = @($verdicts | Where-Object { $_ -like "FAIL*" }).Count -eq 0
    Add-Content -Path $summary -Value (@("", "result: $(if ($pass) { 'PASS' } else { 'FAIL' }) in $([int]$clock.Elapsed.TotalSeconds) s") + $verdicts)
}
if (-not $ok) { exit 1 }
