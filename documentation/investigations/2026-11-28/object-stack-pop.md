# Object stack pop invokes target 0x20

Documentation handoff, November 28, 2026. Branch: `investigate/object-stack-pop-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

One 0.31.9 abort has lr=82464948 and target 00000020. sub_82464908 loads the final object from a count/array pair, then calls vtable +4 before decrementing count.

## Check against existing fixes

The list-last-element guard in offline/franchise/list_guard.cpp handles sub_827992A8 linked lists, not this count/array pop. No matching current fix was found.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The final entry or its vtable is invalid, or count/backing storage no longer agree. Address 0x20 is a bad dispatch target, not an omitted guest implementation.

## Start here

Track container count, array base, final object and its vtable through the producing interpreter operations. Check underflow, stale entry and duplicate release independently.

- `sub_82464908`: `generated/default/nhllegacy_recomp.0.cpp:49119` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Minimize the triggering menu/script input sequence with container mutation tracing. Save the first inconsistent count/entry and verify normal push/pop/destruction on the current build.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `object-stack-pop.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
