# Production log review and implementation handoffs — November 28, 2026

Reviewed newer uploads and both production Blaze slots read-only. No implementation or production mutation was made. Each linked branch is based independently on master `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` and changes documentation only.

## Findings

- 64 submitted logs, including 37 crash reports, plus all 1,000 retained sync traces were reviewed. Collection finished around 16:09 UTC; a later check found no newer uploads.
- Eight matches have explicit relay DESYNC evidence. The actionable later matched-client case has identical checkpoint buffer hashes but different post-placement physical coordinates. See the first handoff.
- All 1,000 traces parsed; 170 upload-time groups (155 multi-client) had no mismatching shared checksum values within each group. The retained set starts around November 27 22:50 UTC; seven desync games are older, and game 5151 lacks the affected peers in its matching upload burst. Upload groups are not a reliable match ID, and weak checksum agreement is not complete state equality.
- All reports predate 0.31.10. This is not evidence that today's release introduced a regression.
- The issue briefs distinguish observed symptoms, suspected causes, source locations, existing fixes and the E2E artifact needed to confirm a repair. Current-build reproduction remains required.

## Independent branches

| Issue | Branch / handoff | Evidence scope |
|---|---|---|
| Opening faceoff diverges after identical checkpoint buffers | [`faceoff-placement-desync.md`](faceoff-placement-desync.md) (was branch `investigate/faceoff-placement-desync-20261128`) | 2 submitted log(s) |
| Guest allocator metadata corruption in allocation and unlink paths | [`guest-heap-metadata.md`](guest-heap-metadata.md) (was branch `investigate/guest-heap-metadata-20261128`) | 8 submitted log(s) |
| Team-source setter dereferences an absent service result | [`team-source-setter.md`](team-source-setter.md) (was branch `investigate/team-source-setter-20261128`) | 2 submitted log(s) |
| Global object cleanup calls a small integer as a function | [`global-cleanup-vtable.md`](global-cleanup-vtable.md) (was branch `investigate/global-cleanup-vtable-20261128`) | 2 submitted log(s) |
| ActionScript/native interpreter reads an invalid guest value | [`apt-native-read.md`](apt-native-read.md) (was branch `investigate/apt-native-read-20261128`) | 1 submitted log(s) |
| UI object destruction calls a null vtable entry | [`text-object-destruction.md`](text-object-destruction.md) (was branch `investigate/text-object-destruction-20261128`) | 1 submitted log(s) |
| Player attribute table lookup reads an invalid address | [`player-attribute-read.md`](player-attribute-read.md) (was branch `investigate/player-attribute-read-20261128`) | 3 submitted log(s) |
| Player state indexed write escapes its backing buffer | [`player-state-write.md`](player-state-write.md) (was branch `investigate/player-state-write-20261128`) | 1 submitted log(s) |
| Replay teardown dereferences an invalid node during unlink | [`replay-node-unlink.md`](replay-node-unlink.md) (was branch `investigate/replay-node-unlink-20261128`) | 1 submitted log(s) |
| Guest stack walker reads across an unmapped stack boundary | [`guest-stack-walker.md`](guest-stack-walker.md) (was branch `investigate/guest-stack-walker-20261128`) | 1 submitted log(s) |
| Object stack pop invokes target 0x20 | [`object-stack-pop.md`](object-stack-pop.md) (was branch `investigate/object-stack-pop-20261128`) | 1 submitted log(s) |
| Indexed object callback dispatches a null function | [`object-array-dispatch.md`](object-array-dispatch.md) (was branch `investigate/object-array-dispatch-20261128`) | 1 submitted log(s) |
| SDL audio thread accesses a null buffer or object | [`sdl-audio-callback.md`](sdl-audio-callback.md) (was branch `investigate/sdl-audio-callback-20261128`) | 2 submitted log(s) |
| Background teardown walks an invalid linked-list node | [`asset-list-teardown.md`](asset-list-teardown.md) (was branch `investigate/asset-list-teardown-20261128`) | 1 submitted log(s) |
| Game startup fails during DLL initialization despite installed VC runtime | [`launcher-dll-init.md`](launcher-dll-init.md) (was branch `investigate/launcher-dll-init-20261128`) | 2 submitted log(s) |
| Blaze requests dereference a missing authenticated player | [`blaze-session-null.md`](blaze-session-null.md) (was branch `investigate/blaze-session-null-20261128`) | 45 primary exceptions |
| HUT ViewCards passes a null card list to LINQ | [`hut-viewcards-null.md`](hut-viewcards-null.md) (was branch `investigate/hut-viewcards-null-20261128`) | 7 primary exceptions |

## Existing fixes and excluded leads

| Candidate | Decision | Reason |
|---|---|---|
| 0.31.5 unanimous-skip replay freeze | existing fix | 148845f, merged PR #238 Already changed native skip semantics; do not create a duplicate replay-freeze branch. |
| Intermission resets period/score | existing fix | 4375037 and 95f65ba, merged PR #239 Both client and relay now restrict checkpoint identity; no newer evidence justifies another identical fix. |
| Early slow-client input loss | existing fix | e622661, merged PR #235 Early four desync games predate this fix. The included placement handoff uses a later game explicitly logging 3000 queues. |
| Front-end service null call at lr 82A2FA8C | held: existing fix, recurrence unverified | cda948b Eight later reports match an already-guarded path. Verify actual binary and NHL_SERVICE_GUARD, then distinguish cached lifetime failure before reopening. No duplicate branch. |
| Camera refresh near sub_834665B0 | held: existing fix, recurrence unverified | 823697a Two later reports overlap existing context guards; exact host symbols and enabled guard need verification. No duplicate branch. |
| PostgreSQL 57P01 during HUT squad request | operational event, not established code defect |  Server says administrator terminated the DB connection at November 28 06:04:29 UTC. Do not call it a broken HUT squad loader. |
| GPU Submission abort | driver/device-loss event, software cause unproven |  One 0.31.9 report explicitly says graphics device lost. Reporting is already implemented; no application fix established. |
| Older GPU Commands abort | insufficient evidence |  One 0.31.4 report has only SDK offsets and a preceding ~5,937-second present gap; exact symbols/original error are missing. |
| Other barrier fallback log lines | not a demonstrated additional bug |  Nonzero busy masks/900-record deadlines can be the bounded fallback. Presentation is not proven stuck forever, and checksum-aligned peers continued playing. |

## Evidence and repeatability

Selected evidence beside each handoff is redacted and hashed. Full player logs, binaries and journals remain local under `out/desync-review-20261128/`; the archive hashes are recorded in `review-summary.json`. Player names are retained only in report file identifiers so an operator can locate the source. Endpoints and local user paths are removed from committed excerpts.
The `analysis/` scripts collect production data read-only and scan it locally. Run `collect.py` first to refetch what retention still holds, then `inventory_analysis.py`, `scan_traces.py` and `crash_analysis.py`. They write local files beside themselves; copy them into an ignored output directory before running. The original capture cannot be reconstructed after retention prunes it without the retained local archives.
For future live matches, preserve trace copies from both checksum groups and include game ID, slot, executable/runtime hash, C1 archive identity, pre/post placement state and per-record input diagnostics. Never infer a CPU simulation defect solely from pointer bytes or a trace upload.

## Recommended order

Start with missing Blaze sessions and HUT ViewCards (direct unchecked server paths), then the matched faceoff-placement divergence and recurring allocator failures. Single reports with unknown build identity are lower-confidence investigation leads. They must be reproduced against verified current master before code changes.

## Outcomes (2026-11-29)

| Issue | Outcome |
|---|---|
| Blaze requests with no authenticated player | **Fixed**, PR #247. `ServerManager.RequirePlayer`: `ERR_AUTHENTICATION_REQUIRED` instead of a NullReferenceException in the 6 handlers of the 45 exceptions (+ GetAccount, ResetDedicatedServer, legacy SubmitGameReport); CancelMatchmaking with no search is a no-op. Rig `tools/test_blaze_protocol.ps1`: master 9 failures, fix 0. |
| HUT ViewCards null card list | **Fixed**, PR #247: a request without `CARD` decodes as null (an empty list is fine): no cards. The same rig also found HUT off on a new database (tables made after `ResetClubs`), fixed. |
| Opening faceoff diverges after identical checkpoints | **Root cause found and fixed** (crash-guards PR): the placement pushes a skater out from the dot by his cached height scale `float[u32[player+0xB0]+0x1C]` (height/73), which the C1 archive does not hold and which presentation events and the faceoff draw rewrite. Game 5119's three wingers sat at exactly 76/73 and 75/73 of the spot on one copy. Online, every on-ice skater's scale is set from his height before placement. E2E `scripts/faceoff_scale_e2e.ps1`: fix off, a skewed copy splits, and two copies with no injection also placed differently (77/73 vs 76/73, the prod bug on its own); fix on, all three copies the same placement and tick-for-tick identical (runs 2 and 4). |
| Team-source setter null call | **Fixed** (crash-guards PR): `sub_82AB7250` done natively with a check, like its getter. `scripts/null_guards_e2e.ps1` 14/14 (the setter is reached in Play a Friend menus; an injected missing source is skipped; the match plays). |
| Launcher 0xC0000142 | **Diagnosis added**, PR #248: a second start under a debug loop names the DLL whose `DLL_PROCESS_ATTACH` failed (entry-point breakpoints; Windows tells a debugger nothing). The next report will name it. |
| Global cleanup vtable 0x1A3/0x1A5 | **Not fixed; narrowed.** Both reports are offline 32-team leagues where, right after the 32-team Entry Draft order was built, the league event log (*0x83BDCAB0) already had "0 of its 7 listeners callable" (gmc_fixes.cpp warning): the same object the cleanup later destroys was overwritten at the draft. The draft-pick table (keys up to 1343 against a 1260-row table in old saves) is **not** the writer: the database looks rows up by key and checks inserts against capacity (sub_827A2A98, error 19). Also ruled out (static, 2026-11-29): a listener overflow (the log, 5,100 bytes from sub_82BBAF58, category 9, has room for 100 `{object, priority}` entries at +16; 7 were registered) and a dangling or replaced global (one maker, sub_82B1A6A0 -> sub_82BBAF58, which returns early when the global is set; one destroyer, league teardown sub_82B09710 -> sub_82BB5D60, which clears both globals after the deleting destructor sub_82BBAFD0). Paths after the draft that use the log: CPU draft 82B6F488 -> 82B686C8 -> 82B65CA8 -> 82B5BA18 (event 16), sub_82B6AA10 -> sub_82B69A20, prospect signing sub_82B4BAB8 -> sub_82B28348 -> sub_82B9B108; none writes the shell's first word. Next: `NHL_WATCH=*83BDCAB0+0:4,*83BDCAB0+10:8` in a 32-team Be a GM league advanced to the draft. |
| Player attribute read / player state write / object array dispatch | **Not fixed; same cluster.** All five reports are offline 32-team leagues (`[gmc32] 32 NHL teams (an offline league)`), the attribute reads 20-70 s after a mode opened, through front-end natives (sub_82AB2EF8, sub_82AC0418 -> sub_82B8CDD0). Most likely the same 32-team corruption as above, not separate bugs; no guard added (it would read or write freed memory anyway). |
| Guest allocator metadata | **Not fixed; same cluster.** 6 of the 8 reports are 32-team league sessions (TrickyHaze x5 with a junior team of 59 players, BersBora); the other two (gunkygordo, MrFish) are online matches and may be the older allocator-list family (heap_guard.cpp). |
| Text object destruction, APT native read | **Not fixed; same cluster likely**: both in 32-team leagues (a new one; a GM Connected sim with "side 1 has nobody on the ice"), unknown build. |
| SDL audio callback | **Not fixed.** Symbolised against the shipped rexruntime.dll (the local release build is byte-identical): SDL's playback thread walks the device's logical-device list (+0xD0, next at +0x38) into freed memory; the 11-23 report found log text in an SDL stream. Host-heap use-after-free, writer unknown. The SDK's SDL is a dev snapshot (release-3.4.0-428, "3.5.0") but its audio code is nearly 3.4.0's. |
| Replay node unlink, guest stack walker, object stack pop, asset list teardown | **Not actionable yet**: one report each (two of unknown build), no reproduction; the handoffs stand. |
