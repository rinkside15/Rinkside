# Indexed object callback dispatches a null function

Documentation handoff, November 28, 2026. Branch: `investigate/object-array-dispatch-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

One 0.31.9 abort ends at lr=82BE3974/target 0. In sub_82BE38B8, this+20 selects an entry from the array at this+8; that object vtable +8 is then called.

## Check against existing fixes

No current guard targets sub_82BE38B8. Existing list and service guards operate on different structures. Keep this separate until the common-heap-corruption hypothesis is proved.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

An invalid current index, an empty/stale array entry, or a dead callback object reaches an unchecked dispatch. Nearby allocator crashes from the same client could be related, but that is not proven.

## Start here

Record this+8, this+20, actual capacity, selected entry and object lifetime before the call. Correlate with allocator first-corruption evidence before introducing a second workaround.

- `sub_82BE38B8`: `generated/default/nhllegacy_recomp.63.cpp:68670` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Repeat the reported menu/load cycle with array and object lifetime tracking; retain a minimal input sequence and first-invalid-entry dump. Require correct callback delivery on healthy entries.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `object-array-dispatch.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
