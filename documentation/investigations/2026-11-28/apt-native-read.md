# ActionScript/native interpreter reads an invalid guest value

Documentation handoff, November 28, 2026. Branch: `investigate/apt-native-read-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

One report faults in sub_82497160+0x7D2 reading guest 001F003C, with the 82480AF8/82481278/825AC900 interpreter chain. The report has no trustworthy release version.

## Check against existing fixes

The existing script_stack_guard.cpp checks specific stack boundaries; no evidence establishes it covers this invalid operand. Unknown version means reproduce on current master before implementing.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

An invalid script value/object or stack entry is consumed by the interpreter. Exact host offset is not a PPC instruction offset, so the faulty guest operation remains unlocalized.

## Start here

Verify the affected build first, then symbolize the exact host instruction and instrument script opcode, stack bounds and value tags immediately before it. Trace the producer of the invalid entry.

- `shared/runtime/script_stack_guard.cpp`
- `sub_82497160`: `generated/default/nhllegacy_recomp.2.cpp:17256` (generated reference; never edit generated code).

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Replay the corresponding menu movie/actions using the menu rig with opcode/value tracing; keep the failing input sequence, first bad value and screenshot. Do not add a broad interpreter return-on-null patch.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `apt-native-read.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
