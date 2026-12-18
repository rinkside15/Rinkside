# Playable demo of the pre-faceoff presentation barrier (online/client/netplay/story_barrier.cpp).
#
# Runs scripts\e2e\three_humans.ps1 (local servers, three game copies, a 3 on 3 Team Play match, all
# driven to the opening faceoff by scripted pads), then leaves the match running for -Minutes with
# your controller merged into Player1 (NHL_DEV_PAD_REAL=1, a bigger window). Players 2 and 3 stay
# idle, so they watch every story and pre-faceoff presentation to the end.
#
# What to look at: at a stoppage, a period end or the intermission story, press A on Player1 to
# skip. Your copy is then done before the others:
#   - this build: the faceoff comes at most 3 s later (NHL_STORY_STRAGGLER=90 records), and the log
#     says "[story-barrier] <gate>: ... (first ready at A, busy slots M cut)";
#   - -Old (NHL_STORY_STRAGGLER=0, every copy, the 0.28.1-0.29.0 behaviour): your copy holds the
#     last frame until the idle copies finish their presentation, then jumps to the faceoff.
# Logs: out\online-local\p1\nhllegacy_p1.log (grep "story-barrier"). Stop everything with
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\online_test.ps1 -Stop
#
#   powershell -ExecutionPolicy Bypass -File scripts\e2e\prefaceoff_demo.ps1 [-Old] [-Minutes 30]
#   -Exe <path>   game program (default: the dev build out\build\win-amd64-vk-ffx\nhllegacy.exe)
#   -Window WxH   Player1's window (default 1280x720); Players 2 and 3 stay small (light copies)
param(
    [switch]$Old,
    [int]$Minutes = 30,
    [string]$Exe = "out\build\win-amd64-vk-ffx\nhllegacy.exe",
    [string]$Window = "1280x720"
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$env:NHL_STORY_STRAGGLER = if ($Old) { "0" } else { "90" }   # every copy must use the same value
$env:NHL_TEST_P1_ENV = "NHL_DEV_PAD_REAL=1,NHL_VK_WINDOW=$Window"
$tag = if ($Old) { "old" } else { "new" }
$out = Join-Path $repo "out\e2e\prefaceoff_demo_$tag"
Write-Host "[demo] straggler wait: $(if ($Old) { 'off (old behaviour)' } else { '3 s (this fix)' }); Player1 = your controller once the match is on"
& (Join-Path $PSScriptRoot "three_humans.ps1") -Out $out -Exe $Exe -Format 3 -PlaySeconds ($Minutes * 60) `
    -Budget ($Minutes * 60 + 600) -Lock (Join-Path $repo "out\e2e\game-run.lock")
Write-Host "[demo] done; story-barrier lines from Player1's log:"
Select-String -Path (Join-Path $repo "out\online-local\p1\nhllegacy_p1.log") -Pattern "story-barrier" |
    Select-Object -Last 20 | ForEach-Object { $_.Line }
