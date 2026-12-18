# Player desync investigation, November 25, 2026

Production was inspected read-only over SSH. No service was restarted and no fix was deployed.
Downloaded player reports, traces, both slots' November 25 logs and verification output are kept in
`out/desync-investigation-20261125/` (local diagnostic data, not release content).

## Diagnosis and proposed fixes

### Build verification and PR handoff (November 26)

Re-ran `cmake --build out/build/win-amd64-vk-ffx --target nhllegacy`:
exit code 0, `ninja: no work to do.` The current configured game target is
up to date. Local artifacts `out/build-verification-20261126.log` and
`out/build-verification-20261126.json` retain the output, timestamp and game
executable SHA-256. This is an incremental build check, not a new match E2E;
the one-voter stress case described below remains unverified.

Attempted to create the requested documentation branch with
`git switch -c documentation/desync-loading-review`, but the session permits
only read access to `.git` and Git could not create the branch ref. No branch,
commit, pull request or merge was created in this verification pass. The
existing working changes remain on `fix/desync-loading-investigation`.

Follow-up verification after the user's branch/PR authorization again returned
exit code 0 (`ninja: no work to do.`). Output and the executable SHA-256 are
saved in `out/build-verification-20261126-followup.log`; SHA-256 is
`A59409CD1FE8CBA5927D5430DA91496B086E1ECBF2E251CEB5553DD0E4BC86AC`.
No compile errors required source changes. This repository has no `app/` folder.
Authorization does not change this session's read-only Git metadata permissions.

To publish from a local terminal with write access to Git metadata:

1. Run `git switch -c fix/desync-review` from the repository folder.
2. Select the intended changes with `git add -p`. Add any required new source
   files explicitly (for example `git add online/client/network/peer_address.h` when staging
   its callers); local captures and Craft metadata are not PR source files.
3. Review `git diff --cached`, then run
   `git commit -m "Fix online desync handling and document investigation"`.
4. Run `git push -u origin fix/desync-review`. Open
   <https://github.com/rinkside15/Rinkside/compare/master...fix/desync-review>
   and choose **Create pull request**, then **Create draft pull request**.

The new branch inherits the existing branch's commits. Review the complete
GitHub diff against `master`, including inherited commits, before publishing.
Keep the PR in draft while the remaining one-voter match failure is unresolved;
the incremental build result alone does not establish a desync fix.

### Master synchronization after investigation (November 26)

Fetched `origin/master` successfully; its current tip is `e9637575e18cc0689211e2fd96a1d1591330f2e3`.
Merged it into this branch in `062d8ca`. Resolved equivalent script-clock code
and documentation overlaps, preserving the online hold and offline exception.
The relay loading deadline, its existing checks and the earlier local-skip
change are now inherited from master rather than separate working-tree ports.

Restored all 24 saved local files and verified their Git-normalized contents
match the pre-merge snapshot. The backup stash remains available. Retained the
user-requested unanimous skip policy, receive-side routing correction and native
loading diagnostics. Current master does not contain those later changes, and
its `c1_capture.cpp`, `lobby_positions.cpp` and `sim_camera_gate.cpp` match this
branch's corresponding code; the merge supplies no additional Team Play
checkpoint/placement fix. No tests, game launch, push or deployment was performed
during synchronization. The detailed findings below still have their stated
verification limits.

### Focused Team Play review (November 26, 04:03 UTC read)

Artifacts: `out/teamplay-review-20261126/`, with the two earlier game-4930 traces
and analysis script in `out/loading-root-cause-20261126/`. Production remains
read-only; no service restart, deployment or game launch was performed.

**Desync narrowed to two trajectories.** Added same-match traces from RadMatt and
proneflipper to EggyB69 and DMy. The first pair agrees with the relay's majority,
the latter pair with slots 8/9. Recomputed the *original* game's checksum from
every captured snapshot (puck's single-precision `(z+y)+x` bits, the 40 players'
`floor(x)+floor(z)` contributions, and the captured signed short): zero
reconstruction errors across all four files. All 70 shared records can be compared.
At the first snapshot (game time 297), only player objects 12 and 33 have
different x/y/z positions. At the first sync mismatch (1617), puck bits are
`BFB436E2` on all four, short is zero on all four, and the checksum difference
is exactly those two players' floor contributions: object 12 is 2 versus 1;
object 33 is -12 versus -13. This yields `BFB43853` versus `BFB43851`.
The +192 differences reported by the generic byte compare are owner pointers
(`trajectory_body.h`), not evidence of differing float state.

Repeat the analysis at idle priority with one CPU using:

```powershell
py -3 out/loading-root-cause-20261126/teamplay_contributions.py `
  out/loading-root-cause-20261126/20261126-005408-EggyB69.bin `
  out/teamplay-review-20261126/20261126-005408-RadMatt.bin `
  out/loading-root-cause-20261126/20261126-005435-DMy.bin `
  out/teamplay-review-20261126/20261126-005435-proneflipper.bin
```

Saved result: `4930-contributions-four.json`. The opening C1 at stream record
1876 already contains a nine-versus-two archive split (62 bytes). That is still
pre-agreement data. None of these four files supplies loaded-archive hashes,
post-placement hashes or an on-ice role mapping for objects 12/33, so the first
faulty calculation remains unknown. A checksum agreement before 1617 also does
not establish identical simulation state: floor rounding hid the earlier
position differences. Do not weaken the checksum or suppress these votes.

**A current loading failure is confirmed separately.** Downloaded the new
`20261126-040152-1emil.log` and game 4965's relay journal. The client logs
StartMatch at 23:00:26.243 local (04:00:26.243 UTC). All six players continue
exchanging transport keepalives, with zero gameplay inputs in the 04:00:44
NETSTATS interval. Five players leave between 04:00:47 and 04:00:50. Only then
does the relay log all-ready (04:00:50.362). The remaining client leaves its
session at 23:01:12.611, followed by its first A tick at 23:01:13.984, and never
reaches the first faceoff. It is a pre-simulation startup wait, not a desync
during play. That report also drops four stale type-8 lobby messages at five-
second intervals; their causal role has not been established.

Added bounded `[match-load]` diagnostics to the original `sub_828AD300` loading
gate: stage, unchanged pass/wait result, elapsed host time, poll count and stream
index, on transitions and once per ten seconds of waiting. They cover online
Team Play and Versus, use no extra threads and never force progression. The
saved report predates this diagnostic, so it cannot identify the waiting stage.
The next same-session report on a rebuilt client can distinguish the original
asset/render/setup gate from an input-exchange wait. This is instrumentation,
not a confirmed Team Play gameplay fix.

The changed `versus_repeat.cpp` object compiles successfully (`object-build.txt`),
with its existing `getenv` deprecation warning. Compilation and trace analysis
ran at idle priority with one-CPU affinity. No game executable was linked and
no game/audio/GPU test was started. Artifact/source hashes are in `sha256.csv`.

### Current-server follow-up (November 26, 03:33 UTC)

Read production journals for both Blaze slots since November 25 21:30 UTC and
downloaded the six newer client reports, without changing services. Artifacts are
in `out/loading-root-cause-20261126/`. The user confirms both friend Versus and
Team Play loading problems; neither should be bypassed by forcing simulation
through the game's original readiness checks.

Found and corrected a receive-side routing defect in `online.cpp`. Native UDP
receives remembered any non-local, non-loopback source as `g_last_peer`, including
the configured server; tunneled receives remembered every source. Server payloads
also entered the first-packet cache searched by `PeerFor`. A server reply after a
real player packet therefore replaced the fallback player address with the
server. `SendDatagram` could send subsequent XLSP-addressed friend traffic back
to that server instead of the player. Both receive paths now use the same
`peer_address.h` policy: only nonzero remote player candidates, excluding this
client, the configured server and the XLSP loopback alias, can update either
remembered address or client-id packet cache. Real virtual, LAN, public and rig
player addresses remain accepted. Server packet delivery itself is unchanged.

Recorded failure cases before implementing the correction in the small
`tools/tests/test_peer_routes.cpp` harness. With the former receive policy, a real
loopback UDP player packet followed by a server packet fails "server reply
preserves the remembered player" (`routing-before/result.txt`). With the corrected
policy, all checks pass, including sending the next game datagram to the real
player and excluding server payloads from player candidates (`routing-after/`).
Runs use idle priority and one CPU; no game, sound, GPU or production test clients
are launched. Repeat with `tools/tests/test_peer_routes.ps1 -Out <new-folder>`.

Compiled the current `online.cpp` and `story_barrier.cpp` objects sequentially
with Ninja `-j1` at idle priority and single-CPU affinity (`object-build.txt`).
Both compile successfully with existing `getenv` deprecation warnings. This is
object compilation only; no new game executable was linked or deployed. The
final repeatable runner records results and source/executable hashes under
`routing-final/`.

This establishes a routing defect and a bounded fix, **not** that it caused the
reported friend stalls. The saved friend report has network tracing disabled;
the new uploads do not provide both players' diagnostics from a currently stuck
friend match. Cross-PC game loading on this patch remains unverified.

Team Play is a separate lead: game 4930 has two disagreeing slots (8/9), first
reported at game time 1617, nine peers `BFB43853` versus two `BFB43851`.
The EggyB69 and DMy traces reproduce those exact states at 1617 after matching
through 1287; the comparison is saved in `4930-trace-compare.txt`. Their recorded
wall-clock starts differ by about two hours, so match association uses the relay
membership and matching state/time sequence rather than wall time alone. Their
raw body bytes already differ at time 297; that alone does not identify a causal
simulation field. No new checkpoint or simulation patch is justified by this
comparison. Newer reports also include GPU aborts and menu null calls, which are
separate from a demonstrated loading deadlock.

### Implementation follow-up on this branch (tests deferred)

Subsequent user requirement: skipping must require every active player's vote.
Verification scenarios for the existing three-copy rig: `-OnlyP1Skips` must leave
all presentations playing; the default all-player presses must skip together;
no presses must allow natural completion; a departed slot must not retain a vote
requirement; a new gate visit or match must clear earlier votes. Spectators must
not vote. These game scenarios remain unrun to avoid launching GPU/audio clients.
The implementation now gates the native skip predicate before it can end scripts,
rather than allowing an individual skip and holding that player on the last frame.

Inspection of `fix/desync-loading-investigation` found the connected-contributor
quorum guard, online pre-StartMatch clock hold, offline-load exception and bounded
friend-loading diagnostics already implemented in `4cedcb1`. Two fixes referenced
below as present on master were still absent from this branch. Ported their code
from the locally available history:

- `f57a4cd`: `LoadDeadline` starts a 60-second deadline at the first player ready;
  the relay drops remaining loaders when lag kicks are enabled and checks readiness
  on every pre-match tick, including after departures. Head-to-head games cannot
  start with only one player remaining.
- `f63c401`: presentation skips publish Busy without In, so they count as done
  without starting the shared straggler cutoff. Gate exit and match start clear
  the skip latch. All copies still decide readiness from the staged input record.

Ported the existing deadline checks before the relay implementation and added the
upstream `three_humans.ps1 -OnlyP1Skips` option while preserving the existing local
pause-menu edits. No tests or builds were run for this follow-up, as requested.
The earlier verification results below are historical and do not validate these
working-tree changes. The client-side abort after a dropped loader remains a
known limitation (see [relay game flow](../servers/zamboni.md)). The causes of the
cross-machine simulation divergence and friend-loading stall remain unresolved;
no conditional archive, placement or packet-routing patch was selected.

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
`powershell -NoProfile -ExecutionPolicy Bypass -File out/latest-update-verification/tools/tests/test_sync_departures.ps1 -Out out/latest-update-verification/repeat`.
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
Use `tools/analysis/desync_compare.py` with only one match's trace files; never combine all uploads just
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
powershell -NoProfile -ExecutionPolicy Bypass -File tools/tests/test_sync_vote.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tools/tests/test_sync_departures.ps1 -Out out/sync-departures
powershell -NoProfile -ExecutionPolicy Bypass -File tools/tests/test_relay_telemetry.ps1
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
hold and offline-load exception into `online/client/netplay/det_clock.cpp`; added bounded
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
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e/coop_friend_versus.ps1 -Out out/friend-loading-repeat -OneVsOne -Budget 600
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
& scripts/e2e/coop_friend_versus.ps1 -Out out/friend-loading-review/resumed-e2e -OneVsOne -Budget 900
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
`<downloads>/NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs)/NHL Legacy Edition (USA, Europe) (En,Fr,De,Sv,Fi,Ru,Cs).iso`.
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

## Local completion checks (November 26)

User requested muted, low-resource local checks and confirmed no second PC is
available. Artifacts and repeatable runners are under `out/bug-completion-20261126/`.
The native client and current local server sources were rebuilt serially, at idle
priority and one CPU. A workspace-local, SHA-512-verified official ASP.NET 8.0.34
runtime supplies the missing server framework; nothing was installed globally.
Game copies use small windows, a 30 FPS cap, mute, disabled voice and reduced
texture cache budgets. Production has not been changed.

`teamplay-all-checked/`: 5-on-5, three local clients, unanimous votes, loading and
30 seconds of gameplay passed. All copies opened the storyteller gate at index
225 and loaded identical archives/placement. Observer TCP was disabled in this
first run, so agreement requests timed out; this run does not verify that path.

`teamplay-one-checked/`: the one-voter policy passed, but the old 150-second wait
budget expired before kickoff. `teamplay-one-complete/` extended that wait to 240
seconds and enabled local observer TCP. Gameplay then exposed a reproducible C1
agreement defect: ordinal 1 and input sequence 228 matched, but local X was
2681/2708/2675. The relay grouped by X and returned each copy's own archive.
P1/P2 archive hash was `710cfe0c1ce9ab62`; P3 was `81b32736ecbb2ab6`.
Post-placement hashes likewise split. Aligning by game time showed P1/P2 identical
on all 252 common live samples, while P3 differed on all 252 full hashes. This is
actual state divergence, rather than only a digest counter alignment issue.

First correction attempt: relay agreement grouped by the existing faceoff ordinal and input
sequence, and clients validate those fields instead of requiring identical X.
Ordinal separates repeated sequence bytes; sequence rejects another input
boundary. The first archive and take tick are loaded through the existing native
restore. Local X/R, spectator snapshots and native input processing are unchanged.
Both client and relay must be rebuilt. No cross-PC cure is claimed from this local
reproduction.

The E2E verdict also missed a DIFFER run starting before kickoff and continuing
through gameplay. It now checks the run end, returns failure for any failed
verdict, and supports an explicit counter alignment only with matching C1 identity.
Raw CSVs and unaligned failing artifacts remain available for review.

The first resumed C1 run (`teamplay-one-resumed/`) correctly grouped ordinal 1,
sequence 106 despite X=2831/2759/2834. All archives and placement hashes matched,
but P3 diverged at game time 0xBA. P1/P2 stayed identical on 328 common live game
times; P3 differed on 320 of 331. The main RNG still uses a private count of A
ticks since StartMatch. Digest counts before this faceoff were 1863/1807/1864,
so that count is demonstrably not shared after the full presentation.

Before changing the RNG phase, failure cases to verify: different pre-faceoff
A counts must converge at the shared restore; the reset must happen before
native restore/placement draws; all copies and observers must use the same
ordinal; a match restart must clear the prior phase; offline play and the
existing RNG-off setting must retain their behavior. Existing full-game failing
artifacts precede this proposed change. Causal attribution of the later P3
failure remains provisional until the next E2E run.

`teamplay-one-phase-skew/` deliberately flipped archive byte +0x13A3 on P3.
The relay returned source X=2565 to clients at X=2567/2582; P3 loaded the first
archive and all post-placement hashes matched `3fdb7fde704a99cb`. This verifies
the repair path with differing local counters. A reset of the main RNG's private
counter at the restore was insufficient: all phase seeds were `7ee22f69`, but
P1 later differed from P2/P3 at game time 0xC9. The before-reset A counts were
1687/1689/1689. That candidate is not a verified cure.

The next candidate uses the native restored game tick (AD+0xA8) for per-A seeds
after the shared faceoff, retaining the ordinal phase. Input trace diagnostics
are opt-in and bounded to 32 live ticks. This lets the next E2E distinguish
input differences from state drift at the first bad tick rather than inferring
causality from an opening hash alone.

The bounded input capture (`teamplay-gameclock-input/`) found producer-header
sequences 100/228/232 for the same first faceoff. r8-feeder-seam claim 4 confirms
that the simulation never reads that header sequence. Requiring it for archive
agreement split the faceoff again; the corrected key/validation is ordinal alone.
This changes archive agreement only; spectator replay metadata remains intact.

It also exposed active scripts when a presentation gate released on a fallback
or straggler cut. Readiness alone did not execute the native end/flush path.
The gate now uses the same flush and second script-end sequence as native
rematch/live-join cleanup before returning ready, once per visit. The next
all-voter and one-voter local runs check this combined behavior.

`friend-checked/` passed the real invite, loading, first faceoff and 60 seconds
of movement/shooting without reported desync or lost connection on both clients.
This is a local two-client tunnel check, not cross-PC proof. The later native
AD-tick seeding refinement applies only to Team Play; the friend seed path is
unchanged from that successful run.

`teamplay-one-cleanup/` reached faceoff on every client, but produced zero live
samples; the strict coverage check correctly failed. The barrier hold discarded
its saved pending request when a later script requested sub-state 2 again, and a
nested presentation could overwrite game+0x38 (resume) with current state 2.
The next change preserves the native non-script resume state throughout the
hold rather than assuming the resume state is always 1. Failure cases: retain a
pending resume across another request for 2; reset it at match start/gate exit;
honor pause requests; leave offline/barrier-off paths alone; preserve a native
non-script resume of 0 as well as 1. This full-game no-live artifact predates the
resume repair.

### Final implementation scope after correcting test coverage

The experimental main-RNG phase/native-clock, forced script cleanup and resume
repair were removed. The no-live/short-live failures did not establish the
assumed state bug: a slow client ended at native game time 168, just before the
puck drop (normally about 175); another had only five live samples. Thirty wall
seconds from faceoff entry was insufficient under the requested resource limits.
The rig now waits for `[probe] live play started` on every client before its
30-second gameplay period, with bounded waits and strict shared-live coverage.
Native presentation cleanup, resume handling and RNG behavior are retained.

Retained fixes: unanimous Team Play skip voting; server datagrams excluded from
remembered friend peers; native load-stage diagnostics; archive agreement keyed
by faceoff ordinal. The first archive is validated by ordinal and size; local
X/R/header sequence remain replay metadata. The latter fix was exercised by
real TCP checkpoint exchange and an intentional archive-byte mismatch.

Master was fetched again after the pause; it remains
`e9637575e18cc0689211e2fd96a1d1591330f2e3`, already merged in `062d8ca`.
Earlier experimental artifacts remain evidence and are not final-build passes.

`teamplay-one-final/`, with the experimental simulation changes removed, failed:
P2 never reached faceoff/live play; P1/P3 shared 1566 live game times and differed
from 222 onward on 1529. The injected archive mismatch was repaired. This is a
real remaining progression/desync failure, beyond the earlier coverage mistake.

Static reading of sub_8330C9B0 showed its non-return side effect: clearing
SitcomData+0x24 bit 0x01000000 on an accepted online request. The unanimous hook
now delays that latch clear with the return result; local request fields still
consume normally so votes do not leak into another presentation. The upcoming
`teamplay-one-vote-effects/` checks this correction. No experimental cleanup,
resume-state rewriting or RNG phase changes are present in that client.

The all-voter control (`teamplay-all-final/`) passed actual live coverage:
132 shared game times on both comparisons, all full hashes identical. The
one-voter stress case remains open. Native SYNCHING update sub_8330D2C8 sets
own 0x10, then accepts AllValidHave(0x10) at return address 0x8330D304. Its entry
sub_8330D000 separately raises 0x200; exit clears that membership bit. The f5
research documents stale 0x10 barriers and players chaining states inside one
A tick. A current-phase membership guard is the next bounded hypothesis.

Before implementing it, failure cases: a stale all-0x10 record must not release
a client before all active players entered SYNCHING; native waiting/exit work
must still run; remember an all-0x200 record so a later client is not trapped
when the first player clears 0x200; reset per visit/match; ignore departed slots
and require newly valid slots to enter; leave spectators, other flag-query call
sites, offline play and the barrier-off setting unchanged. The guard will log
when the original readiness result was true but membership was incomplete, so
the next real-game run can establish whether this condition actually occurred.

### SYNCHING guard run and frame-skip phase (November 26, evening)

Master re-fetched: still `e963757`, already merged in `062d8ca`; nothing new to merge.

`teamplay-one-sync-members-before-skip-align/` (guard built in, copies in step: live play
started within 1 s wall time on all three): every copy reached SYNCHING, FACEOFF and live
play, so the progression failure of `teamplay-one-vote-effects/` did not recur. The guard
never logged `held early ready`; this run does not show that it was needed. All copies
loaded archive `710cfe0c1ce9ab62` and placement hash `3fdb7fde704a99cb`. P2 and P3 were
identical on all 445 shared live game times; P1 (the only skip voter) split at game time
198 (+22 ticks), first in AD+0xAC for two ticks, then the away team, never re-converging.

Cause found for that split: the frame-skip counter of sub_828A0360 (object +0x1C). While
every valid staged slot shows 0x200 it counts 1..6, skips the gameplay modules on counts
5 and 6 and wraps; otherwise it resets to 0. Live play steps 2 of every 3 records. The C1
archive does not hold the counter. At the same faceoff record (`seq 42` on every copy)
the captured counters were P1 0, P2 2, P3 2. The local index offsets at X (+25, -17
records = +50, -34 frames) are both 2 mod 6. From the restore on, P1 reached odd game
times one record early (`t1` at X+1 against X+2), so it simulated different frames of
the same input stream. The spectator join already applies `skip_counter` at X
(`observer_join.cpp` `JoinApplyXEntry`); the player restore did not.

Tried and reverted (`c1_capture.cpp` `AlignSkipCounter`): on a usable agreed checkpoint,
shift the copy's live counter by (source counter at X - own counter at X) mod 6.

Drifted reruns (`teamplay-one-skip-align-run1-drifted/`, `-run2-drifted/`): under the
idle-priority, one-CPU limits P3 entered SYNCHING about 45 s (wall time) before P1/P2; P2
never left SYNCHING and P1 left 50-66 s later. With copies that far apart the relay fills
a lagging player's slot with Empty while that copy applies its own input locally
(zamboni.md, "Input"), so those runs compare different records and prove nothing. That
wall-time drift and P2's SYNCHING stall remain open.

In-step rerun (`teamplay-one-skip-align-normal/`, runner `-Priority Normal`; live play
within 2 s on all copies; archives repaired to `710cfe0c1ce9ab62`): the shift fired on P1
and P3 (`0 at X, the first copy's 2: 3 -> 5`), yet every pair split (P1/P2 at +18 ticks,
P2/P3 at +18, P1/P3 at +75). After the shift P1 and P3 shared one record phase; P2, the
source, kept another (game time 1 at X+1 on P1/P3, X+2 on P2). P2's restore was also at
X+2 against X+1, and P2 reached kickoff (game time 175) 14 records later (X+263 against
X+249). The premise that every copy runs the same records from X to the restore is false,
so a counter delta at X cannot align them. The change was reverted: it modified sim state
without an effect on agreement.

Open lead for the next session: identical archives and game time, but a different number
of non-advancing records between X and kickoff per copy (1 record at the restore, 14 by
kickoff). Compare per-record skip-check results (sub_828A0360 return and counter) and the
staged 0x200 mask from X to kickoff on all copies; probe CSVs already give the per-tick
game time to align them.

### Skip phase per consumed record (November 26, night)

Branch `diag/skip-phase-trace`. Rig traces, off by default: `NHL_PROBE_SKIP_TRACE=1` logs one
`[skip-trace]` line per sim frame from the first SYNCHING (skip result, counter, game time,
staged masks, `used=` = byte 2 of the record the last OCUQ pop read); `NHL_PROBE_INPUT_TRACE=1`
now also logs the popped record per live A tick. `tools/analysis/skip_trace_compare.py p1.log p2.log
p3.log` lines copies up at X and then per consumed record.

Findings (`out/bug-completion-20261126/teamplay-one-*-trace*/`):

- The 0x83B3A88C `main` hash in `[probe-input]` is per-copy local state; comparing it
  suggested shifted inputs, which was wrong.
- Every copy gives each record the same number of frames. Copies enter FACEOFF on
  different records (X at record 208 / 210 / 208 in `teamplay-one-used-trace-3`), so the
  skip counter's phase per record differed on every copy (offsets of 2 mod 6), game time per
  record differed by one tick, and the copies split at kickoff. The run that passed without a
  fix (`teamplay-one-pop-trace`) happened to share the phase.
- Keying on the skip trace's `seq` (the next unread record) is arrival-dependent; key on the
  popped record. Lining up by local index at X (the reverted `AlignSkipCounter`) is wrong for
  the same reason.

Tried, then removed (it patched a symptom; see the root cause below). `AlignSkipPhase` in `c1_capture.cpp`: each copy kept the
last 256 frames' (popped seq, frames left, counter before the check). The checkpoint carries
the X frame's key in an optional `SKP1` tail after the controllers (older readers and the
relay ignore it; no format version change). At the restore the copy finds the agreed X frame
among its own (or waits up to 600 frames for it) and shifts its counter by (source - own)
mod 6, so every copy runs the first copy's phase. `probe.cpp`'s OCUQ pop hook now always
records the popped seq and frames left (the record hash only under the input trace).

Rig results of that fix:

- Counter shift only (`teamplay-one-phase-align`, `-2`, `-3`): 2 PASS, 1 FAIL. In the failing
  run the shift jumped over an odd number of non-skipped counts on one copy, which flips the
  sim trigger's A/B alternation (its tasks run on every other non-skipped frame: A = AI and
  physics, B = presentation and replay). The passing runs happened to flip every copy alike.
- Counter plus A/B alignment (`teamplay-one-phase2-1`, `-2`; the third run was stopped for
  low memory): both FAIL. In `-2` counter, skips and tick type then match on every record,
  but P3's game time AD+0xA8 is one tick ahead on every record: P3 entered FACEOFF two
  records earlier and ran one more A tick before the restore, and the archive does not
  reset AD+0xA8. Patching one phase at a time does not converge.

Open: the copies are already out of phase before FACEOFF (X on different records). The next
step is to find why X lands on different records although the staged flags that end
SYNCHING are identical in every record, probably because SYNCHING's update runs on A ticks
and the A/B phase already differs. A fix there, or aligning the whole sim position at R,
should replace these patches.

### The copies consume different record streams (November 26, late)

`NHL_PROBE_SKIP_TRACE` now starts at the first STORYTELLER and logs the game
sub-state and `h=` (FNV-1a of the popped record without byte 3). Do not key frames on the record's byte
2: it repeats over dozens of records while a sender is idle.

`teamplay-one-hash-trace` (P1/P3 split), lined up on one record hash that occurs once in
every copy: the records' contents are identical on all three copies for 1708 records, and
per stream index the counter, skips and A/B ticks match until P3 enters FACEOFF early. At
index 1783 (PRE_FACEOFF), P3 never consumed record `f89d3552` that P1 and P2 both did; from
there P3's content runs ahead (51 records off by the faceoff), and P2's drifts by up to 7
records against P1 during idle stretches. The relay's NETSTATS show starved ticks (80-91
per window) on every slot, i.e. ticks where it substituted `Empty` for a missing input,
while each copy merges its own input locally (zamboni.md, "Input").

So the skip-phase symptoms above are downstream: copies reach FACEOFF on different records
because their input streams already differ. Next: find why a copy consumes a different
record (Empty substitution on starved ticks against the copy's own local input, or the
`RecipientInputsConsumedSinceLastTick` pairing) and make every copy consume the relay's
stream exactly.

Record contents (`teamplay-one-rec-trace-2`, `[skip-rec]` lines: the popped record's bytes,
logged when they change, not in live play; P1/P2 split). The QueueManager handler hook
(`[probe-qm]`, `probe.cpp`) shows no input dropped on any copy (`teamplay-one-qm-trace`: 6000
in per slot, none held, short or lagged). By stream index the records are identical on all
three copies up to index 1603. From 1604 (PRE_FACEOFF) they differ in byte 2 (the first present
slot's sequence) and in byte 9 of individual pads (+0x75, +0xBD, +0xC9: pads 0, 6 and 7); the
same pad values appear on every copy but at different stream indices, ahead on one copy for
its own pad and behind for another's. So the per-slot inputs are paired with different
records per copy: a real input-stream divergence, not a hashing artifact. The relay logged
about 113 starved ticks per 5 s for slot 0 (it receives about half as many inputs as ticks),
no catch-up ticks, no duplicates.

Next: per slot, list the stream index at which each pad value first appears on each copy, to
see whether the shift comes from Empty repeats (multi comm, `sub_83210B60`), the own-entry
consumed-count path (`sub_82583288`) or the relay's folding of Supersedable inputs
(`Player.EnqueueInput`).

### Root cause: a copy that falls behind drops inputs (November 27)

`[probe-pkt]` (`probe.cpp`, hook on the comm's packet parser `sub_82583288`, rig only): all three
copies received the same 5144-5146 relay packets with identical entries per slot, the local
slot's (from the consumed count) included (`teamplay-one-pkt-trace`). The divergence is after
the packets.

`teamplay-one-room-trace` (P1/P3 split): the QueueManager handler hook now also checks
whether a post that passes every gate left the slot's queue (`qm+8+4*slot`, first 0x40 bytes)
unchanged. P1 and P2: never. P3: from stream index 1309 (PRE_FACEOFF, 00:28:21-00:28:25)
inputs of all three slots were not queued (200 logged, the log cap). P3 ran at 10-14 fps
then, so its sim fell behind the relay's 30 Hz and its per-slot queues filled; the handler
(`sub_8313E540`, vfn 0x18 "room" false at 0x8313E6C8) then throws the input away. Every later
record on P3 pairs inputs differently from the other copies, so it reaches FACEOFF on another
record and splits. A slow PC in a real match can do the same.

The handler decodes the message and updates the slot's previous-record state
(`qm+0x19C+slot*0xFC`, `sub_83145230`) before the room check, so a dropped message cannot simply
be re-posted later. Fix options: give the per-slot queues more room (the queue class and its
capacity are not identified yet; they are not built in the QueueManager constructor
`sub_831438D0`), or hold the decoded record host-side when there is no room and push it ahead
of later ones, replaying the handler's post-push work.

### Fix: room for 3000 received inputs per player (November 27)

`online/client/lobby/input_queue_room.cpp` hooks the CUpdateQueue constructor `sub_8360CBC8` and, for
its call from `sub_8313AA50` (return address 0x8313AA98, capacity 200), passes 3000: about
100 s of relay ticks, about 740 KB per player from heap category 29 instead of 50 KB. A queue
only holds what was received, so a copy that keeps up never uses the room; a copy that falls
behind keeps every input and plays them in order, as the other copies do. Off with
`NHL_INPUT_QUEUE_ROOM=0`.

Rig (`-Mode one -Priority Normal`, three copies on one PC):

- 600 records (`teamplay-one-queue-room-2`): P1 and P2 still filled their queues. During
  STORYTELLER / PRE_FACEOFF a presentation (B) tick cost 60-90 ms per copy, so copies consumed
  about 10 records a second against the relay's 30.
- Letting a lagging copy run up to 30 frames per pass (OCUQ count `sub_8313A808`, stock cap 10)
  did not help: throughput is CPU-bound, the render fell to 0.3 fps and the rig counted two
  copies as down (`teamplay-one-room3000-1`). Removed.
- 3000 records (`teamplay-one-room3000-2`): PASS, the three copies identical on every compared
  live tick. P1 and P2 still filled 3000 records near the end of the run (index ~3650), more
  than 100 s behind the relay after about 270 s of presentation on the overloaded rig; that is
  past anything playable, and the relay's lag and sync-vote rules handle such a copy.

The skip-phase alignment was removed from `c1_capture.cpp`. The diagnostics stay, rig only:
`NHL_PROBE_SKIP_TRACE` (`[skip-trace]`, `[skip-rec]`), `NHL_PROBE_INPUT_TRACE` (`[probe-input]`
with the popped record, `[probe-qm]` handler counts and not-queued posts) and
`NHL_PROBE_PKT_TRACE` (`[probe-pkt]`, one line per relay packet). `tools/analysis/skip_trace_compare.py`
lines copies' skip traces up at FACEOFF or per consumed record.

Results with the 3000-record queues (one-voter rig): `teamplay-one-room3000-2` PASS,
`-3` FAIL, `-4` PASS, `-5` PASS (X 3277 on every copy); the all-voter control
`teamplay-all-room3000-1` PASS (X 208 on every copy). Before the fix about 3 of 25 one-voter
runs passed. In each, X (FACEOFF enter) was the same stream index on every copy
(4252, 3581, 4206, 3277); before the fix it differed in every run that reached FACEOFF. `-3` split
for another reason: P1's own milestone archive differed from P2's (the relay's
CheckpointCompare: 50 bytes, +24FE and +3F02-+3F12). P1 loaded the first copy's archive, as
the agreement does, yet its faceoff placement (`[faceoff-state] kind=team`) still differed:
team 0's wingers and team 1's centre depth. This is the open archive mismatch of
"Opening faceoff" above (the C-pick split): `[probe-sec]` (`probe.cpp`, BeginSection
`sub_82E292F0`, rig only) puts +24FE in the second player record (+0x2D of object 1's
sections, which start at +24D1, 0x60 bytes per skater) and +3F02 after the 40 players
(tPuck / tReferee / BehaviourModels / GameState). Section starts on this build: AD +1304,
ACTOR_GLOB +1C94, SitcomData +1D54, TeamStrategy +1D5D / +20E7, ForecheckAnalysis +1E3B /
+21C5, players from +2471. Per-copy state outside the input stream; not addressed here.
