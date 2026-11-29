# Guest stack walker reads across an unmapped stack boundary

Documentation handoff, November 28, 2026. Branch: `investigate/guest-stack-walker-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

A 0.31.6 crash reads guest 703A0000 in sub_825FADB8, called from 82E56838/82E56CB8. The address is a stack-region boundary and the generated routine follows guest back-chain links.

## Check against existing fixes

Crash reporting/null guards and input-queue expansion do not bound this generated guest walk. No later source fix for this routine was found.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

A corrupt/terminal back-chain or missing stack bounds check makes diagnostic unwinding itself fault, potentially hiding the original failure. It is not established that this is the first fault.

## Start here

Capture the original exception/assert reason before unwinding, the thread stack extent and each back-chain link. Stop only the diagnostic walk at a verified bound/cycle; do not suppress the original error.

- `sub_825FADB8`: `generated/default/nhllegacy_recomp.13.cpp:22427` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Run a controlled guest error on both a valid and a deliberately malformed bounded stack chain, through the real error-reporting path. Save original error plus bounded backtrace and verify no secondary access violation.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `guest-stack-walker.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
