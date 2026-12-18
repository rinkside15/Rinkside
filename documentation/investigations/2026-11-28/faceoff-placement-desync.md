# Opening faceoff diverges after identical checkpoint buffers

Documentation handoff, November 28, 2026. Branch: `investigate/faceoff-placement-desync-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Eight relay games logged DESYNC on November 27: 5034, 5035, 5045, 5046, 5119, 5133, 5141, 5151. Game 5119 has matched client diagnostics: both X=1317/R=1319 checkpoint buffers hash to 6e988f8db60203ad with take_tick=0. At placement R=1320 their trajectory hashes are c0c7e60de566aca3 and e84b38660ad57c9b. Object 12 is x=-4.495/z=7.801 versus -4.318/7.493; objects 32 and 33 differ too. Relay first disagrees at gt=957 (6 vs 2).

## Check against existing fixes

PR #227 / 7905735 added diagnostics, not a placement fix. PR #232 did not establish this cause was cured. PR #235 / e622661 expanded input queues; both 5119 clients explicitly log 3000-record queues. The period-reset fixes 4375037/95f65ba reject another faceoff, but this case has identical X and buffer hash, so those guards do not cover it. Games 5034/5035/5045/5046 predate the queue fix and are historical context only; the actionable same-buffer placement evidence is game 5119 after that fix. Do not create four extra branches for the earlier games.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

Checkpoint bytes alone do not determine the subsequent placement. A local control/pick/lineup state, restore side effect, or post-restore placement input is not synchronized. The logged buffer hash is before the original restore call; this does not prove the restore consumed identical complete state. Different heap pointers are not evidence of simulation divergence.

## Start here

Instrument immediately before/after the original restore and sub_833DEAE0 phase-1 placement. Compare the placement inputs, AD state, team strategy/lineup and controller ownership for the three differing objects. Keep input record alignment separate from wall-clock time. Do not change sync-vote tolerances to hide a one-bit checksum mismatch.

- `online/client/diagnostics/c1_capture.cpp`
- `online/client/lobby/lobby_positions.cpp`
- `online/client/diagnostics/desync_trace.cpp`
- `online/zamboni/ZamboniDedicated/SyncVote.cs`

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Run the existing three_humans.ps1 rig with different C/LW/wing selections and at least three clients, including one-voter and all-voter skips. Save C1 archives, per-record inputs, before/after placement snapshots and digest comparison; repeat multiple stoppages. Require matching physical state after placement, not just matching weak checksum sums.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `faceoff-placement-desync.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
