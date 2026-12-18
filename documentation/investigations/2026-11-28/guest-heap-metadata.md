# Guest allocator metadata corruption in allocation and unlink paths

Documentation handoff, November 28, 2026. Branch: `investigate/guest-heap-metadata-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Eight reports span sub_82716AF0 (4), sub_82718288 (1), sub_82718F78 (1), and allocator-dispatch abort lr=82713854 (2). Several are 0.31.9, including four repeat failures from one client and an unrelated client. Faults include a write to guest 00032E0B and a read from 49430004.

## Check against existing fixes

799c665/c98deba guard the framework allocator list at the outer free hook. They do not validate all internal allocation/unlink paths shown here; 0.31.9 reports postdate those fixes. Existing shared/runtime/freelist_lock.cpp must be audited before adding another lock.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

Free-list links, allocator objects or block headers are damaged before the reported access. This may be double-free/use-after-free, a concurrent allocator mutation or an earlier overwrite. The reports are grouped by the shared allocator call chain, not asserted to share one corrupting writer.

## Start here

Capture the allocator instance and header/prev/next values before sub_82716AF0, 82718288 and 82718F78 mutate them; watch the first corrupt word. Correlate heap category and caller. Confirm whether free-list locking covers these paths. Avoid skipping an arbitrary invalid free as a substitute for finding the writer.

- `shared/runtime/heap_guard.cpp`
- `shared/runtime/freelist_lock.cpp`
- `sub_82716AF0`: `generated/default/nhllegacy_recomp.24.cpp:15890` (generated reference; never edit generated code).
- `sub_82718288`: `generated/default/nhllegacy_recomp.24.cpp:19399` (generated reference; never edit generated code).
- `sub_82718F78`: `generated/default/nhllegacy_recomp.24.cpp:21252` (generated reference; never edit generated code).
- `sub_827136F8`: `generated/default/nhllegacy_recomp.24.cpp:8148` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Exercise repeated menu transitions, match load/unload and roster screens under the menu-monkey/online rigs, with allocator snapshots and a retained first-corruption dump. Require no corrupt links, hangs or crashes across repeated runs.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `guest-heap-metadata.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
