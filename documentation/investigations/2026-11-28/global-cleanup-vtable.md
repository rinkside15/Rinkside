# Global object cleanup calls a small integer as a function

Documentation handoff, November 28, 2026. Branch: `investigate/global-cleanup-vtable-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Two aborts end at lr=82BB5D94 with targets 000001A3 and 000001A5. sub_82BB5D60 reads a global object, tests only object!=0, then invokes its first vtable entry before clearing the global.

## Check against existing fixes

Current null_guards.cpp covers other services/list cases, not sub_82BB5D60. Neither the team-source getter nor player-type table fix validates this global destructor call.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The object/vtable is stale, overwritten, or not the expected type at cleanup; these small targets are not missing registered guest code. The responsible writer is unknown.

## Start here

Trace the global at 0x83BDCAB0 (lis -31810, offset -13648), its object lifetime and vtable. Identify why cleanup sees scalar data as a callback.

- `sub_82BB5D60`: `generated/default/nhllegacy_recomp.62.cpp:43306` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Repeat enter/back/exit sequences for the triggering menu with write tracking on that global. Preserve first-invalid-vtable bytes and stack plus a repeatable menu sequence; require clean normal teardown.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `global-cleanup-vtable.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
