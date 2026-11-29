# SDL audio thread accesses a null buffer or object

Documentation handoff, November 28, 2026. Branch: `investigate/sdl-audio-callback-20261128`.
Base: `7e1c2bd5efb74e2e1118c5af9946be6c5da60cec` (master, shipped in 0.31.10).

## Observed evidence

Two reports (0.31.5 and 0.31.9) crash on SDLAudioP15/P19. They share rexruntime offsets +82959D/+8295CA -> +82D1DD -> +852C2E; accesses are read 0x18 and write 0x20 (the latter in VCRUNTIME140).

## Check against existing fixes

Audio device fallback and XMA zero-output-buffer patches address opening/decoder failures. These are later SDL playback-thread null accesses; do not duplicate those patches or assume VCRUNTIME140 is itself defective.

There is no new current-build reproduction in this review. A later report is evidence of recurrence, not proof of a root cause. Verify the exact installed executable, runtime and relevant guard settings before changing an existing fix. Version `?` and `online: no` in direct-launch reports can mean the launcher environment was absent; do not infer a trustworthy build or game mode from them.

## Working diagnosis

An SDL callback/conversion buffer or associated object is null or freed. A callback/device teardown race is plausible, but exact SDK/SDL symbols are required before naming the object.

## Start here

Symbolize those addresses with the matching release rexruntime PDB, not an arbitrary current DLL. Inspect SDLAudioDriver::SDLCallback, stream destruction and output-device changes. Capture device/channel state and allocation failure paths.

- `third_party/rexglue-sdk/src/audio/sdl/sdl_audio_driver.cpp`

Source inspection used current tracked code and generated references. Host `exe+offset` / `sub_...+offset` values are host offsets, not PPC instruction offsets. A `(near sub_...?)` label is approximate and must not be hooked as though exact. Look up guest functions in `documentation/re/function-index.md`; read `documentation/re/hooking-guide.md` before a hook. Preserve deterministic simulation and the one-hook-per-function rule.

## Verification required before calling it fixed

Play game audio while repeatedly switching/disconnecting output devices and loading/unloading matches. Keep device event logs, matching symbols and crash dumps; require no callback after teardown and no null destination.

First reproduce the failure on the identified build, then confirm the fix on current master with a repeatable E2E artifact. No unit tests or implementation changes were made in this investigation.

## Evidence and collection scope

The accompanying `sdl-audio-callback.evidence.json` contains source file names, SHA-256 values and selected crash/server evidence. Raw private player logs and sync binaries are retained locally in `out/desync-review-20261128/`, not committed. The local `collection.json`, `inventory.txt`, `trace-scan.json` and scripts preserve collection/analysis details. To refetch a retained report, read `/opt/nhl/match/reports/<filename>` over SSH; retention may already have pruned it. Raw server evidence is in the matching `/opt/nhl/slots/<slot>/build/logs/server-<slot>-<day>.log`.

Upload window: November 27 00:00 UTC through the November 28 collection (~16:09 UTC): 64 submitted logs and all 1,000 retained binary traces, plus both slots' November 27/28 logs and journals. Upload time is not occurrence time. These reports predate the 0.31.10 deployment; they do not prove a new release regression.
