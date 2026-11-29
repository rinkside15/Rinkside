# Player attribute table lookup reads an invalid address

Documentation handoff, November 28, 2026. Branch: `investigate/player-attribute-read-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Three reports share sub_82B792B8+0x9E and the 82B88200/82B8CDD0/82AC0418 caller chain; the newest is 0.31.9 and reads guest 19BBBBFA.

## Check against existing fixes

427d591 guards sub_829D2918 player-type name lookup. These faults occur in sub_82B792B8, a different table path, and recur in 0.31.9. Do not duplicate the player-type guard.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The generated routine uses an input index to read a packed halfword table, copies a 116-byte record and performs derived lookups. A bad base/index or invalid record can escape into an unmapped address. The exact host load needs localization.

## Start here

Capture the incoming base/index and the 116-byte selected record; validate table sizes against the loaded roster/save. Establish whether a sentinel or malformed roster index reaches the lookup.

- `sub_82B792B8`: `generated/default/nhllegacy_recomp.60.cpp:59225` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Replay the affected player/roster menu with bundled and migrated roster saves, including out-of-range/sentinel records in a controlled rig. Save the offending record and menu replay; require valid boundary behavior and unchanged normal attributes.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `player-attribute-read.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
