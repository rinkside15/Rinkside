# UI object destruction calls a null vtable entry

Documentation handoff, November 28, 2026. Branch: `investigate/text-object-destruction-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

One report aborts at lr=825AFB00, target 0, through 825AFA98 -> 828268F0 -> 828268A0 and the UI interpreter. The generated body calls the input object r30 vtable +0 at this return address.

## Check against existing fixes

No current override for sub_825AFA98 was found. Nearby text-layout hooks are different functions. Unknown version requires checking the current release binary before treating this as a confirmed current regression.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The UI object is stale or its destructor entry was cleared. An earlier lifetime/ownership fault is more likely than a missing codegen function at address 0; precise object type remains unknown.

## Start here

Track r30 and its first word from creation to this destruction call, including whether the 828268F0 path releases it twice. Capture the preceding UI action, object bytes and allocation/free call sites.

- `sub_825AFA98`: `generated/default/nhllegacy_recomp.10.cpp:43548` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Use the menu monkey with the exact triggering screen/action sequence and object lifetime instrumentation. Save first double-release/overwrite evidence and a minimized replay, then verify ordinary menu teardown.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `text-object-destruction.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
