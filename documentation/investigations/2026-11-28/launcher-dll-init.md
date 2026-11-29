# Game startup fails during DLL initialization despite installed VC runtime

Documentation handoff, November 28, 2026. Branch: `investigate/launcher-dll-init-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Two launcher reports have no game log and show exit 0xC0000142. They list all four VC runtime DLLs and game-local amd_fidelityfx_vk.dll/rexruntime.dll; the listed Vulkan loader is 1.2.141.0 on Windows 10 build 19045.

## Check against existing fixes

c67ab90/5dcc46e already detect missing VC runtime, report startup failures and separate runtime manifest files. These reports contain that reporting and installed runtime libraries; do not reapply the missing-runtime fix.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

A loaded DLL initialization routine fails before normal game logging. The failed DLL is unknown; the old Vulkan loader is a lead, not proof. This differs from a missing-runtime DLL exit 0xC0000135.

## Start here

Collect Windows loader/SideBySide events or loader snaps and the complete dependency version/hash set for the exact install. Determine which DllMain fails before recommending a runtime or driver change.

- `tools/rinkside-rs/crates/core/src/launch.rs`
- `tools/rinkside-rs/crates/core/src/updater.rs`

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Reproduce cold launch on the affected dependency/driver configuration, save loader diagnostics and launcher outcome, then verify first game log/window appears after the actual dependency fix.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `launcher-dll-init.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
