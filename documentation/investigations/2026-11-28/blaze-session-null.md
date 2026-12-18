# Blaze requests dereference a missing authenticated player

Documentation handoff, November 28, 2026. Branch: `investigate/blaze-session-null-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

45 primary server exceptions across UserSettingsLoad/LoadAll/Save, GetServerGame, ServerGame constructor and AddGameParticipant dereference missing player/session state. Counts exclude duplicate Program warning stack traces. The latest GetServerGame failures are November 28 at 15:35:44 and 15:43:06 UTC.

## Check against existing fixes

Current master still has unchecked lookups and GetServerGame(ServerPlayer) dereferences serverPlayer directly. None of the recent HUT, queue, barrier or roster fixes removes these paths.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

Commands can reach handlers after the connection-to-player lookup no longer resolves, or before login completed. Several handlers use null-forgiving ! then dereference unconditionally. Session removal/replacement races need correlation.

## Start here

Correlate command connection IDs with login/logout/disconnect and ServerManager.ByConnection changes. Define a consistent protocol-level unauthenticated result at command boundaries, preserve teardown, and prevent stale sessions from modifying another player.

- `online/blazeserver/ServerManager.cs`
- `online/blazeserver/Components/Blaze/UtilComponent.cs`
- `online/blazeserver/Components/Blaze/GameManager.cs`
- `online/blazeserver/ServerGame.cs`

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Use real Blaze protocol connections: call settings and matchmaking before login, after logout, and concurrently with disconnect/relogin. Require explicit errors, no server exception and successful normal authenticated requests; save command transcript and server journal.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `blaze-session-null.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
