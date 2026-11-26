# Player desync investigation, November 25, 2026

Production was inspected read-only over SSH. No service was restarted and no fix was deployed.
Downloaded player reports, traces, both slots' November 25 logs and verification output are kept in
`out/desync-investigation-20261125/` (local diagnostic data, not release content).

## Diagnosis and proposed fixes

### Latest-update review (November 25)

Fetched `origin/master` and reviewed commit `e963757` (PR #232), rather than treating the
older checkout `59dec42` as the latest release. Master already includes the online script-clock
hold through StartMatch (`9225e28`), the 60-second relay loading deadline (`f57a4cd`),
and local-only presentation skipping (`f63c401`). Those behaviors are existing fixes, not
new proposals from this investigation. Their presence does not establish whether games 4876
and 4878 ran those changes; no client build identity has been established for those reports.
The archive/placement proposals below remain conditional diagnostic branches, not confirmed
defects in the latest update. Reproduce on that update before selecting a simulation fix.

The connected-contributor quorum guard is still absent from master's `SyncVote.cs`.
Compiled the latest master's complete relay C# sources with only that guard added, then ran
the existing real-UDP departure runner under both default and precise clocks: both passed.
Artifacts are in `out/latest-update-verification/`: the relay source snapshot, compiled runner,
`departures/default.txt`, `departures/precise.txt`, and tick logs. Re-run the saved snapshot with
`powershell -NoProfile -ExecutionPolicy Bypass -File out/latest-update-verification/tools/test_sync_departures.ps1 -Out out/latest-update-verification/repeat`.
Compilation emitted the existing nullable-event warning for `PlayerLeavingAction`; no errors.

The native checkout build also succeeded (`game-build.txt`, `ninja: no work to do`). This
is a build of the current checkout, not of the latest native sources: merging master was
blocked by read-only Git metadata (`ORIG_HEAD.lock` permission denied). The fetched relay
snapshot provides current-source verification without claiming the branch was merged.

The confirmed local fix protects relay voting when contributors disconnect. It does not yet
explain or cure the simulation divergence reported in games 4876 and 4878. Reviewing the saved
server logs, trace comparisons, Ghidra assembly and verification transcripts again confirms this
distinction; no additional gameplay patch was attempted during this report review.

| Issue | Evidence and confidence | Proposed action | Status |
|---|---|---|---|
| Pending votes retain disconnected contributors | Reproduced exception in the old relay; the filtered list can be empty despite three stored records | Require three connected contributors before judging a vote | Implemented locally and verified; not deployed |
| Game 4876 simulation split | Relay identifies two disagreeing slots; seven available traces first differ at game time 7227 after agreeing through 6897 | Compare affected and unaffected peers' post-agreement archive, placement and lineup diagnostics, then trace the first differing calculation | Cause unresolved; no simulation change justified yet |
| Opening checkpoint archives differ | Seven-versus-two grouping and 54 different bytes before checkpoint agreement | If loaded archives still differ after agreement, fix checkpoint adoption; if loaded archives agree but placement differs, investigate restore/placement; if both agree, investigate subsequent simulation | Conditional proposals only; submitted archives do not prove a restore defect |
| Game 4878 early mismatch | One slot's state sum differs by one bit at time 957; matching per-player trace unavailable | Capture a matched trace set and locate the first differing state before selecting a fix | Cause unresolved |
| Suspected sync-record transport/layout issue | Ghidra dump shows 12-byte records, a 1280-entry ring and up to six queued records per send; consistent with the current hooks | Retain current behavior unless packet evidence or a verified binary comparison contradicts it | No transport patch attempted |

### Fixes actually tried

1. Reproduced the original departure failure: the zero-connected-contributor case throws in
   `SyncVote.Judge` (`sync-vote-before.txt`). This was a baseline reproduction, not a fix.
2. Added the connected-contributor quorum guard. The existing and departure-specific vote
   checks pass (`sync-vote-after.txt`); zero, one or two remaining contributors cannot judge
   a pending vote. This was the only code fix before the friend-loading follow-up below.
3. Verified the patched full relay with real UDP clients leaving before the vote timeout,
   under both clock modes. Remaining clients continue receiving rounds, no remaining player
   is removed, and shutdown succeeds. Telemetry checks also pass. Repeatable runners and
   transcripts are listed below.

Ghidra research and executable identity checks were diagnostic work, not additional fixes.
The native game build passed with no work to do. These checks do not establish that a real
multi-PC match is desync-free. The next release step is a controlled staging match that
exercises departures and normal voting while collecting the same-match diagnostics above;
production deployment and the original desync cure remain unverified. The broader rebuild
comparison previously timed out and explicitly prohibited retrying that comparison, so its
result is still unverified and was not retried during this review.

## Observations

- Slot b, game 4876, port 17668: at 18:33:07 UTC slots 0 and 5 disagreed with seven others at
  game time 7227. The seven available traces from this match agree through time 6897; positions and
  velocities split at 7227, with the same two-player grouping as the relay vote. The captured
  camera-gate byte is zero throughout this comparison, so this trace does not establish a
  camera-gate difference.
- The opening faceoff at stream record 382 already had two groups of archives: seven versus two,
  with 54 bytes different. These are the submitted archives **before** agreement. They do not prove
  different archives were ultimately loaded: the client normally replaces its archive with the
  relay's first checkpoint. The affected players' post-agreement hashes/placement logs for this
  match are unavailable in the downloaded reports. An archive difference is a lead, not an
  established cause of the subsequent split.
- The relay reports those two slots back in step at time 43197, then apart again at 46167; both
  eventually leave. The seven-trace comparison finds a shared state at 42009, earlier than the
  relay's recovery report. Trace overlap and the relay's received votes are different evidence;
  neither proves continuous recovery.
- Slot a, game 4878, port 17600: at 19:05:00 UTC slot 1 differs by one bit in the state sum from
  three other players at time 957. It leaves about three seconds later. No matching trace from
  this short game was present in the downloaded set; its cause remains unknown.
- The later ten-player set uploaded at 19:39:30 UTC is identical at all 270 common records, game
  time 1031943 through 1119393. Desync traces upload for ordinary matches too; an upload by itself
  is not evidence of a desync.

`failing-compare.txt` and `latest-compare.txt` in the artifact folder contain the comparisons.
Use `tools/desync_compare.py` with only one match's trace files; never combine all uploads just
because they share a date. Different clients' clocks also make first-record wall time approximate.

## Confirmed defect and bounded fix

During inspection, `SyncVote.Judge` was found to check the unfiltered record count for its quorum,
then group only connected players. A vote waits up to two seconds; its contributors can leave in
that window. Zero remaining contributors caused an out-of-range exception on the tick thread;
one or two could falsely declare drift or recovery. The fix requires at least three connected
contributors after filtering. It changes no simulation, checkpoint data, voting majority or kick
timeout. The production logs above do **not** establish that this defect caused their divergence.

Failure cases were recorded and regression tests added before the fix. The old implementation
throws in the zero-contributor case (`sync-vote-before.txt`); the fixed implementation passes all
new cases and existing vote checks (`sync-vote-after.txt`). The full relay also builds and passes
the real UDP departure scenario with both clocks (`departures/default.txt`, `departures/precise.txt`,
and their tick logs). The existing relay telemetry suite passes with both clocks
(`relay-telemetry.txt`). Reproduce with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/test_sync_vote.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tools/test_sync_departures.ps1 -Out out/sync-departures
powershell -NoProfile -ExecutionPolicy Bypass -File tools/test_relay_telemetry.ps1
```

Craft Anything's broader rebuild comparison timed out after one minute and explicitly instructed
the builder not to retry it. That comparison remains unverified. The relay was compiled by the
existing runtime/compiler approach; a full Blaze package and a real multi-PC game were not built
or validated in this investigation.

## Follow-up: friend Versus loading reports (21:34 UTC read)

Read production reports and both Blaze journals again, without changing services.
Saved the six reports uploaded at 20:07 through 21:33 UTC and the journal since
20:00 UTC in `out/friend-loading-20261125/`. Games 4895 and 4898 are two-player
peer-hosted friend sessions for pierrebruhneau and etiendre: both sides reported
CONNECTED, then DISCONNECTED during loading. They do not use the dedicated relay,
so its loading deadline and the departure-vote patch do not address this path.

In the host's game-4898 log, StartMatch runs at local 16:10:25.586, but the first
A tick is only at 16:12:17.735, after the friend session was left at 16:12:16.302.
This is evidence of a startup stall, not evidence that the simulation ran for the
server's reported "76.7 s of play". There is no matching guest report: etiendre's
21:28 upload contains a later offline run (script clock off, no online sign-in).
The host's network trace is off, so these reports do not establish a missing
packet, an address-routing error or a particular waiting guest function.

Changes in this checkout: ported upstream `9225e28`'s online pre-StartMatch clock
hold and offline-load exception into `src/det_clock.cpp`; added bounded
`[versus-load]` input-handshake diagnostics to the existing two-player query hook,
including its stock peer-hosted path. No packet routing or simulation input was
changed. A suspected server-datagram/remembered-peer interaction was considered
but not reproduced or patched. These changes are not a confirmed cure for games
4895/4898.

The canonical native build succeeded (`game-build.txt`, two objects rebuilt and
the executable linked; existing `getenv` deprecation warnings only). The existing
full-game friend rig passed before the change (`baseline-run/summary.txt`): both
copies reached the first faceoff and played 60 seconds without a desync or lost
connection. The updated-build and offline checks are recorded alongside it;
their final verdicts are reported below. An attempted delayed-client injection
was blocked by process-inspection permissions before suspension; no injected
delay or recovery is claimed. The first rig attempt could not find a registered
Python; the runnable check uses the available Python runtime through a local
`py.exe` shim and `PYTHONHOME`. The offline rig exposed a concurrent `Add-Content`
failure, fixed by using the same shared write-only append stream as the friend rig.

Repeat the friend check with a working Python 3 `py` command:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/coop_friend_versus.ps1 -Out out/friend-loading-repeat -OneVsOne -Budget 600
```

The saved `out/friend-loading-20261125/offline-check.ps1` repeats the offline
presentation check with online services enabled and no skip after lineups.
Run it after the friend rig finishes: that rig's cleanup stops every game copy
under this checkout and invalidated the first overlapping offline attempt.
Two later report names (21:35/21:37 UTC, nordet2) were listed, but their download
was refused by the execution environment; the saved report review ends at 21:33.
Further diagnosis still needs both players' logs from the same stalled session,
on the rebuilt executable, including the new input-handshake messages. A passing
same-PC match does not establish cross-PC loading reliability.

### Resumed review (21:52 UTC)

Read production reports again over SSH and downloaded the two previously unavailable
21:35/21:37 UTC reports to `out/friend-loading-review/`. Both are version 0.31.4
access violations in `sub_82B81150+0x416`, with menu/script call stacks and no match
StartMatch or first-A-tick evidence. They do not establish a cause for the friend
loading stall. The latest journal also shows the same friends creating game 4901
at 21:41:50 UTC and reporting CONNECTED on both sides at 21:42:01; connection
status alone does not prove the match loaded. Saved journal extracts are in the
same folder. Production remains unchanged.

The earlier updated-build friend run finished successfully: both copies reached
the first faceoff and played 60 seconds without a desync or lost connection
(`out/friend-loading-20261125/updated-run/summary.txt`). Its logs show paired
inputs after about 1 second on the host and 16 seconds on the other copy.
Added StartMatch-completion and first-query messages and a poll count to the
existing bounded loading diagnostics. These distinguish a missing query from
queries that receive no packet or an incomplete player roster; they do not alter
the game's input handling or introduce a timeout into lockstep simulation.

Final native rebuild passed (`out/friend-loading-review/compile.txt` and
`build-final.txt`); the compiler emitted only the existing `getenv` deprecation
warning. The resumed offline check passed all three criteria: match loaded,
wall-clock selection, and live play without skipping the presentation
(`offline-check.txt`, with logs/digest/screenshots in
`out/friend-loading-20261125/offline-alone-1/`).

A fresh friend rig on the final diagnostics build did **not** reach the game:
the local match-server API was unavailable during setup. The first attempt
reported a missing Python encodings module; configuring the bundled runtime's
zip/module paths allowed direct imports and a direct server on port 8471, but
the helper's second attempt still failed before account creation. Both failure
transcripts are retained (`friend-e2e/summary.txt`, `final-e2e/summary.txt`);
neither is evidence of a game-loading regression or a passing final-build
friend match. No cross-PC fix or production deployment is claimed.

### Resumed verification (22:06 UTC)

The installed Python launcher now starts the local match server successfully
without the earlier bundled-runtime overrides. No additional gameplay change
was needed. Rechecked the native build with Windows CMake:
`cmake --build out/build/win-amd64-vk-ffx --target nhllegacy` passed with
`ninja: no work to do` (`out/friend-loading-review/build-resumed.txt`).

The final diagnostics build then passed the full friend-match rig:

```powershell
& scripts/coop_friend_versus.ps1 -Out out/friend-loading-review/resumed-e2e -OneVsOne -Budget 900
```

Both copies accepted the friend session, reached the first faceoff with one
friend on each side, and played 60 seconds without a reported desync or lost
connection. The new first-query messages appeared on both copies, followed by
paired inputs after 1008 ms and 1094 ms. Both logged their first simulation
A tick. The rig reported `RESULT PASS` and stopped the local stack.

The artifact folder contains `summary.txt`, both player logs and screenshots;
`out/friend-loading-review/resumed-sha256.csv` records the executable and changed
source hashes. This supersedes the local setup blockage above. It verifies a
same-PC friend match on the final build; cross-PC loading and the original
production desync remain unverified. Production was not changed.

## Next evidence needed

Collect the same match's post-agreement archive hashes, placement hashes, on-ice lineup logs and
traces from an affected and unaffected machine on the current release. Confirm whether the loaded
archive, placement, or first live calculation diverges before changing simulation behavior. This
patch prevents a confirmed departure-related relay failure; it is not a verified cure for the
cross-machine divergence in games 4876 or 4878.

## Follow-up: local disc identity and Ghidra research

The launcher's `%APPDATA%/NHLLegacyOnline/launcher.json` selects the ISO at
`C:/Users/vezin/Downloads/NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs)/NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs).iso`.
The file is 8,738,846,720 bytes. A read-only XDVDFS root-directory walk found its
`default.xex` at byte 4,358,998,016, length 10,448,896. Its SHA-256 and the installed
`out/build/win-amd64-vk-ffx/game/default.xex` SHA-256 both equal
`d818eb15775c1fee34b057b0fc494b211535d07123230ee45bd7d40991c55624`.
This establishes the executable match, not the identity of every game asset.

Ghidra 12.1.4 ran locally using `tools/ghidra/ResearchSync.java`, with raw input
`out/build/win-amd64-vk-ffx/guest_image_dump.bin`, mapped at `0x82000000` with
`PowerPC:BE:64:64-32addr`. The existing dump is 32,112,640 bytes, SHA-256
`5e243f948e4013956baf75245bcdc9c7265f287072a96db01ab4e67a486ab02c`.
Its unmodified correspondence to the ISO has not been established: it is an existing
runtime dump, not a freshly decompressed ISO executable. The report's assembly shows:

- `sub_8320E8C0` compares the next ring record, modulo `0x500` (1280), using a
  12-byte stride, tag at +0 and words at +4/+8. Returns 0 when a participating
  ring has no next record, 1 on equality, and 2/3/4 for the respective mismatches.
  It skips list entries equal to -1. This corroborates the current hook's layout.
- `sub_8320ECA0` resets its temporary send index from the committed index, copies
  at most six records, and sets packet byte 1's `0x80` bit when records were copied.
  It checks the current packet size against 240 before each 12-byte copy. Repeating
  the call before committing can copy those records again, as the checker hook assumes.
- `sub_8320EDB0` enqueues one 12-byte record, advances modulo 1280, and returns
  false without copying when the next index equals the committed send index.

These are static observations of the recorded dump. Generic Ghidra PowerPC decompilation
does not model Xbox register-save helpers accurately (some apparent argument values
come from helper calls); use the included assembly to verify those claims. No new
simulation change was justified, and the original cross-machine desync cause remains open.

Artifacts are in `out/ghidra-sync-20261125/`: `source-identity.json`, the repeatable
`identify_source.py` walk, `sync-research.txt`, `headless-final.log`, `game-build.txt`,
`relay-check.txt`, and `departures/` transcripts and tick logs. The canonical native build
finished successfully with `ninja: no work to do`; the real UDP departure scenario was
rebuilt and passed for both clocks again. The local shell needed stray double quotes
removed from its inherited PATH and Windows CMake preferred over MSYS CMake; this was
done only in the build process environment. No new full multi-PC match was run.

To reproduce Ghidra analysis in a **new** output directory, set `$GhidraHome` to the
installed Ghidra folder and `JAVA_HOME` to its Java 21 installation, then run:

```powershell
$ResearchOut = "$pwd/out/ghidra-sync-repeat"
New-Item -ItemType Directory -Force $ResearchOut | Out-Null
& "$GhidraHome/support/analyzeHeadless.bat" $ResearchOut SyncResearch `
  -import "$pwd/out/build/win-amd64-vk-ffx/guest_image_dump.bin" `
  -loader BinaryLoader -loader-baseAddr 0x82000000 `
  -processor PowerPC:BE:64:64-32addr -noanalysis `
  -scriptPath "$pwd/tools/ghidra" -postScript ResearchSync.java "$ResearchOut/sync-research.txt"
```

For an existing project replace `-import ... -loader ... -loader-baseAddr ... -processor ...`
with `-process guest_image_dump.bin`; the script reuses the existing functions.

## Branch publication verification (November 25)

Prepared the investigation, relay quorum fix, loading clock correction, bounded
loading diagnostics, departure runner and the offline rig append-stream repair
on `fix/desync-loading-investigation`. Unrelated UI, launcher and rig changes
remain outside this commit. This project is configured with `app_in_root: true`;
its application sources live at the repository root rather than in `app/`.

Rechecked the native target with Windows CMake: build passed (`ninja: no work to do`).
Rebuilt the complete relay and reran the real UDP departure scenario: PASS on both
default and precise clocks, with continued input rounds, no surviving player
removed, and clean shutdown. Repeatable artifacts are under
`out/branch-publish-verification/` (`game-build.txt` and `departures/`).
The existing nullable-event compiler warning remains; there were no build errors.

The explicitly requested `rebuild_check` was invoked for this publication turn.
It timed out after one minute and instructed the builder not to retry; that
broader check remains unverified. No new cross-PC verification or production
deployment is claimed.
