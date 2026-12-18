# Team-source setter dereferences an absent service result

Documentation handoff, November 28, 2026. Branch: `investigate/team-source-setter-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

A null-call abort at lr=82AB72D0 and a 0.31.9 AV in sub_82AB7250 share the same native/caller chain. This native gets a service through 829C3B58, calls vtable +24, saves r3 as r29, then later calls r29 vtable +16 without a null check.

## Check against existing fixes

f9412e3/1f4485b guard sub_82AB7010 (getter, vtable +116). This fault is sub_82AB7250 (setter, +16), not that already-fixed getter. No current setter override was found.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

The +24 result can be absent or stale during the setter, just as the sibling getter can be absent. A null/invalid returned object is a concrete unchecked path, but the correct setter no-op/error semantics must be established.

## Start here

Compare the neighbouring service methods and their absent-object behavior. Capture returned r29, setter arguments and surrounding menu state. Preserve the single +24 call because it has side effects; do not call it twice to probe validity.

- `online/client/gm-connected/team_source_guards.cpp`
- `sub_82AB7250`: `generated/default/nhllegacy_recomp.55.cpp:11454` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Replay the affected team/roster screen transitions from a clean and a migrated roster save. Inject an absent returned object at the setter call in a controlled rig, then verify normal team changes still work. Save screenshots, service trace and crash-free result.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `team-source-setter.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
