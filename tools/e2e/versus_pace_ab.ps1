# Versus on the relay after a stall: A/B of the input send clock fix (online/client/netplay/versus_pace.cpp).
#
# Runs otp_match.ps1 -Versus once per case with NHL_VERSUS_PACE=0 (stock) and =1 (fix) and
# counts, from the relay's tick log, the catch-up rounds (both games at 2x) and the longest run
# of Player2 Empty entries after play started (Player2 muted while the relay repeats). Cases:
#   stall   Player2's process is suspended for -StallMs every -EverySeconds (a PC hitch, the
#           0.4-0.5 s gaps production showed in every Versus game on the relay)
#   outage  Player2's link drops everything both ways for -OutageSeconds every 30 s (LagSim)
#   hold    Player2's uplink is held -OutageSeconds every 30 s, then delivered (E3 on4)
# Writes <Out>\ab.txt (one line per run) and keeps each run's otp_match output beside it.
# Pass: for each case, the fix's catch-up rounds are a small fraction of stock's, no long
# Player2 silence after a stall, and both runs' digests identical from kickoff.
param(
    [string[]]$Case = @("stall", "outage"),
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$GameRoot = "",
    [string]$Lock = "",
    [int]$Seconds = 150,
    [int]$StallMs = 500,
    [int]$EverySeconds = 20,
    [int]$OutageSeconds = 3,
    [string]$Out = "",
    [int[]]$Pace = @(0, 1)
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $Out) { $Out = Join-Path $repo ("out\versus-pace-ab\" + (Get-Date -Format "yyyyMMdd-HHmmss")) }
New-Item -ItemType Directory -Force $Out | Out-Null

Add-Type -Namespace Rig -Name Nt -MemberDefinition @"
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
"@

# Catch-up rounds and Player2's longest Empty run in the play part of a relay tick log.
function TickStats([string]$dir) {
    $file = Get-ChildItem $dir -Recurse -File -ErrorAction SilentlyContinue | Sort-Object Length -Descending | Select-Object -First 1
    if (-not $file) { return "no tick log" }
    $py = @'
import json, sys
ticks = cu = 0; run = best = 0; started = False; slots = set()
for line in open(sys.argv[1], encoding="utf-8"):
    try: d = json.loads(line)
    except Exception: continue
    if d.get("k") != "tick": continue
    e = d.get("e") or []
    kinds = {x["s"]: x["k"] for x in e}
    slots |= set(kinds)
    if not started:
        started = len(kinds) >= 2 and all(k != 1 for k in kinds.values())
        if not started: continue
    ticks += 1
    cu += d.get("cu", 0)
    if d.get("cu", 0): continue
    k = kinds.get(max(slots)) if slots else None
    run = run + 1 if k == 1 else 0
    best = max(best, run)
print(f"play ticks {ticks}, catch-up rounds {cu} ({100.0 * cu / max(ticks, 1):.1f}%), longest P2 empty run {best} ticks ({best / 30.0:.1f} s)")
'@
    $tmp = Join-Path $env:TEMP "versus_pace_ticks.py"
    Set-Content $tmp $py -Encoding utf8
    return (py -I $tmp $file.FullName)
}

foreach ($c in $Case) {
    foreach ($pace in $Pace) {
        $name = "$c-pace$pace"
        $runOut = Join-Path $Out $name
        $ticks = Join-Path $runOut "ticklog"
        New-Item -ItemType Directory -Force $ticks | Out-Null
        $env:NHL_DEDICATED_TICKLOG = $ticks
        $env:NHL_DEDICATED_LAG = switch ($c) {
            "outage" { "127.0.0.3,start=40,length=$OutageSeconds,every=30,loss=1" }
            "hold"   { "127.0.0.3,dir=up,start=40,hitch=30:$($OutageSeconds * 1000)" }
            default  { "" }
        }
        if (-not $env:NHL_DEDICATED_LAG) { Remove-Item Env:NHL_DEDICATED_LAG -ErrorAction SilentlyContinue }
        $rigArgs = @{ Versus = $true; Seconds = $Seconds; Exe = $Exe; Out = $runOut; Env = "NHL_VERSUS_PACE=$pace,NHL_PROBE=1" }
        if ($GameRoot) { $rigArgs.GameRoot = $GameRoot }
        if ($Lock) { $rigArgs.Lock = $Lock }
        for ($attempt = 1; $attempt -le 2; $attempt++) {
        # online_test.ps1 -Stop run from a job can leave this checkout's match server up ("username
        # is taken" on the next run): stop it first.
        Get-CimInstance Win32_Process -Filter "Name like 'py%'" | Where-Object { $_.CommandLine -like "*$repo\online\matchserver*" } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        Get-ChildItem $ticks -File -Recurse -ErrorAction SilentlyContinue | Remove-Item -ErrorAction SilentlyContinue
        $stalls = 0
        $job = Start-Job -ScriptBlock { param($s, $a, $r) Set-Location $r; & $s @a *>&1 | Out-String } -ArgumentList (Join-Path $PSScriptRoot "otp_match.ps1"), $rigArgs, $repo
        if ($c -eq "stall") {
            # Player2 = the later of the two copies. Stalls start 40 s after the relay's tick
            # log appears (the match is loading then), so they land in play.
            $first = $null
            while ($job.State -eq "Running") {
                Start-Sleep -Milliseconds 500
                $log = Get-ChildItem $ticks -Recurse -File -ErrorAction SilentlyContinue | Select-Object -First 1
                if (-not $log) { continue }
                if (-not $first) { $first = Get-Date }
                if (((Get-Date) - $first).TotalSeconds -lt 40) { continue }
                $p2 = Get-Process nhllegacy -ErrorAction SilentlyContinue | Sort-Object StartTime | Select-Object -Skip 1 -First 1
                if (-not $p2) { continue }
                [void][Rig.Nt]::NtSuspendProcess($p2.Handle)
                Start-Sleep -Milliseconds $StallMs
                [void][Rig.Nt]::NtResumeProcess($p2.Handle)
                $stalls++
                Start-Sleep -Seconds ($EverySeconds - 1)
            }
        }
        $text = Receive-Job $job -Wait
        Remove-Job $job
        Set-Content (Join-Path $runOut "otp_match.txt") $text
        $summary = Join-Path $runOut "summary.txt"
        # A run that never reached play (the rig's servers not up in time) is run once more.
        if ((Test-Path $summary) -and (Select-String $summary -Pattern "play started" -Quiet)) { break }
        Write-Host "$name attempt $attempt did not reach play"
        }
        $result = if (Test-Path $summary) { (Select-String $summary -Pattern "^result:" | Select-Object -Last 1).Line } else { "no summary" }
        $digest = if (Test-Path $summary) { (Select-String $summary -Pattern "digests p1_p2" | Select-Object -Last 1).Line } else { "" }
        $line = "{0,-12} stalls {1,2}  {2}  | {3} | {4}" -f $name, $stalls, (TickStats $ticks), $result, $digest
        Write-Host $line
        Add-Content (Join-Path $Out "ab.txt") $line
    }
}
Remove-Item Env:NHL_DEDICATED_TICKLOG, Env:NHL_DEDICATED_LAG -ErrorAction SilentlyContinue
Write-Host "results: $(Join-Path $Out 'ab.txt')"
