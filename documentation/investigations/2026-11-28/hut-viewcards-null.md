# HUT ViewCards passes a null card list to LINQ

Documentation handoff, November 28, 2026. Branch: `investigate/hut-viewcards-null-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Seven primary server errors throw ArgumentNullException(source) in CardHouseComponent.ViewCardsAsync at the request.mCardIdList.Select call. Latest: November 28 11:47:14 UTC. Duplicate Program warning logs are not counted again.

## Check against existing fixes

The 0.31.10 HUT changes modify boosts, gear and economy, but ViewCardsAsync still directly calls mCardIdList.Select. This exception is not covered by the new HUT migration or card-generation fixes.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

An omitted/empty wire list deserializes as null, but the handler assumes a list. Current code still has the unchecked Select. Missing/deleted card results are a second case that must not be conflated with the confirmed null source.

## Start here

Capture the ViewCards request without private account data and compare omitted-list versus encoded empty-list semantics. Return the protocol-appropriate empty result or error and validate nonexistent IDs separately.

- `online/zamboni/ZamboniUltimateTeam/CardHouseComponent.cs`

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Send real HUT ViewCards requests with absent, empty, valid and deleted IDs. Require expected protocol responses and a clean server journal; save request/response transcripts and a normal collection-screen screenshot.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `hut-viewcards-null.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
