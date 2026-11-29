# Player state indexed write escapes its backing buffer

Documentation handoff, November 28, 2026. Branch: `investigate/player-state-write-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

One 0.31.4 report faults writing guest 11F3A5C4 in sub_82B81150+0x416, called by 82B8CDD0 -> 82AB2EF8.

## Check against existing fixes

The player-type fix 427d591 is a separate read/name-table native. No current override or later fix targeting sub_82B81150 was found; latest observed version is older, so current-build reproduction is required.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The function derives 76-byte rows from this+4 and this+296, plus indices at this+308. A bad count/index/backing pointer can produce the invalid destination; exact offending store is not yet proven.

## Start here

Localize the host store, record the input structure, row count and indices, then follow the backing-buffer allocation. Compare a current build against the same save before changing bounds semantics.

- `sub_82B81150`: `generated/default/nhllegacy_recomp.60.cpp:78330` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Exercise the matching player screen with the affected roster/save and boundary indices in a real menu flow. Save the minimal bad record, input sequence, write trace and result.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `player-state-write.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
