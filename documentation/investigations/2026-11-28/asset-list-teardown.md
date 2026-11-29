# Background teardown walks an invalid linked-list node

Documentation handoff, November 28, 2026. Branch: `investigate/asset-list-teardown-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

A 0.31.9 report faults in sub_825DBB98+0x219 through 825CFC20/825D3F38/825D4158 on a guest worker thread, reading guest 7B0EF6E0.

## Check against existing fixes

No current override of sub_825DBB98 was found. This is not the guarded front-end list-last-element function or an XMA decoder entry point.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The routine resets fields, walks the list at owner+332 via node+12 and clears it. A stale owner/node or concurrent mutation can explain the fault; the precise host load needs mapping.

## Start here

Identify the object type from the caller/constructor and capture owner, head/tail and each next pointer before cleanup. Check locking and whether load completion can race cancellation/teardown.

- `sub_825DBB98`: `generated/default/nhllegacy_recomp.12.cpp:16663` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Repeatedly start/cancel menu or match asset loads with ownership tracing enabled. Retain a failing list snapshot and replayable action timing, then verify both completion and cancellation.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `asset-list-teardown.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
