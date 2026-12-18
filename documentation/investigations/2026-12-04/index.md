# Production log review — December 4, 2026

All uploads on the report server (`/opt/nhl/match/reports`, pulled 2026-12-04) were reviewed: 200 logs (crash
reports and match logs, 0.31.10-0.32.4) and the 1,000 retained sync traces. Branch `fix/crash-reports-2026-12-04`
(from master `aa690135`, v0.32.4) guards the crashes below that a guard can end without changing a healthy run.
No crash guard had been added since 0.32.1, so every cluster here was still open.

## Desyncs

About 170 matches in the traces. Compared match by match (not by upload second, which mixes matches), every one
is either in step or shows a 1-record low-bit split that recovers by itself: the known opening C1 archive
mismatch ([desync investigation](../../online/desync-investigation-2026-11-25.md)). Nothing new to fix.

## Fixed on the branch

| Crash (reports) | Cause | Guard | Switch / rig test |
|---|---|---|---|
| Lobby-wide abort at guest lr 828C20C8 (6 copies of one Club Rules 3v3 match, 2026-12-03; 13 reports since 0.32.1) | sub_828C20A0, a sibling of the guarded sub_828C20F8, looks up a component in the container at object +64 with no check; the object's container was gone 15 min into the match | sub_828C2048 / 20A0 / 2150 answer "no component" (r3 = 0) for a null object or container, as the originals do for a lookup that finds none (`online/client/match/component_guards.cpp`) | `NHL_CONTAINER_GUARD=0`; `NHL_TEST_NULL_CONTAINER_SIBLING=<n>` |
| Lobby-wide abort in the input queue (7 copies, 2026-11-30, lr 8313E6D4; an access violation at 83210800) | the QueueManager message handler sub_8313E540 indexes its 12 slots with the received slot, which was -1 | a message for slot >= 12 is dropped and logged `[qm-slot]` (`online/client/diagnostics/probe.cpp`); every copy receives the same messages, so every copy drops it | `NHL_QM_SLOT_GUARD=0`; `NHL_TEST_QM_BAD_SLOT=<n>` |
| Offline 32-team league draft, call to 0 at lr 82AC1740 (10 reports, 5 players) | sub_82AC16E8 calls the team source's +4 with no check (its getter already logs "no team source") | site 1: no source skips the call, as the function does itself when the draft flag is set | `NHL_GUARD_PATCHES=0`; `NHL_TEST_GUARD_SITE=1` |
| Camera refresh, read of guest 0x157C8 (11 reports) | sub_834665C0 reads the selected entry of the replay collection *0x83C31DD4, which replay teardown frees and clears | site 2: no collection reads as no selected entry | `NHL_TEST_GUARD_SITE=2` |
| Player type name on league screens (3 reports, goalie type 43) | sub_82A8F938 indexes the goalie (3) / skater (11) name table with no range check | site 3: a type past its table shows as type 0 (as sub_829D2918's guard) | `NHL_TEST_GUARD_SITE=3` |
| Lobby notification, call to 0 at lr 82E98854 (1 report, joining Team Play) | sub_82E98720 calls the notified object before and after the listeners; a listener can remove it | site 4: no object ends the notification | `NHL_TEST_GUARD_SITE=4` |
| Series query, call to 0 at lr 82AB4990 (1 report, offline series) | sub_82AB4950 asks the series *0x83BD9784 its +280/+284 with no check | no series answers false | `NHL_TEST_GUARD_SITE=5` |
| Career set-up recursion, guest stack exhausted in __savegprlr_19 (5 reports, 2 players, 32-team leagues) | sub_82A4DC78 runs the set-up sub_82A4B7F8 while its set-up byte (+656 → +5396) is 0; the set-up asks sub_82A4DC78 again, and a set-up that stored 0 recursed until the stack ran out | the set-up is not started again for an object whose set-up the thread is already inside; that ask answers from the state as it is | `NHL_CAREER_INIT_GUARD=0`; `NHL_TEST_CAREER_INIT_ZERO=1` |
| Offline 32-team league with Fantasy Draft on: sub_82B792B8 (6 reports), sub_82B81150 (2), sub_82B3A230 (1), very likely the allocator / free crashes (sub_82716AF0, 82718288, 82718F78, 82E57CA0) and the event log *0x83BDCAB0 ones (text such as 'Hock', 'HICA' in pointers) | the draft object (*0x83BDC6A0, 15,892 bytes, class vtable 0x82087B2C) keeps its per-team tables one after another sized for 30 teams: order +324, team ids +444, team blocks +568 (236 bytes), picks +7648 (50 words), words +13648 / +13768, 16-byte rows +13888 / +14368, then the pick list +14848 and a data blob +14856; filled for the league's 32 teams, rows 30 and 31 landed on the next table and the last on the blob | not a guard: `tools/codegen/gmc32_sites.py` stage FD makes the object 31,392 bytes and moves every table to its end with room for 32 (documentation/game/bagm-32-teams.md) | `tools/e2e/fantasy_draft_check.ps1` (canary `NHL_TEST_FANTASY_CANARY=1`) |
| GM Connected league, access violation at 82A079C8 (2 reports, one league, 0.31.11) | the players page reader sub_82B2C268 sets the page's organisation only from one of its players; an empty page left it as stack garbage and sub_82A079C0 marked u8[service + 61 + garbage] | the organisation the loader asked for (sub_82AFFF70) is put there first (`online/client/gm-connected/gmc_trace.cpp`; GM Connected is offline vs the CPU, no match state involved) | `NHL_GMC_EMPTY_PAGE_ORG=0`; no rig |
| GPU crash reports named the wrong cause | the GPU submission thread is called "GPU Commands ..." on newer runtimes | `shared/diagnostics/crash_report.cpp` matches that name too | — |

Sites 1-4 change one instruction inside the game function: `tools/codegen/guard_patch_sites.py` lists the changes,
`tools/codegen/guard_patch_gen.py` writes the patched copies to `shared/runtime/guard_patched.gen.cpp`, and `shared/runtime/guard_patches.cpp`
runs them (`NHL_GUARD_PATCHES=0` runs the originals). Each check is a load and a compare that fires only on a
state the original crashes on, with no guest call added, so copies in a match take the same path.

E2E (light copies on the local servers; artifacts in `out/e2e-1204/<run>/`):

| Run | Rig | Armed | Result |
|---|---|---|---|
| r1-container | `coop_friend_versus.ps1 -OneVsOne` | sibling lookup test, site 2 | PASS, no desync; neither path is reached in 60 s |
| r2-3v3-container | `three_humans.ps1 -Format 3` | sibling lookup test | PASS, 3 copies identical tick for tick |
| r3-3v3-siblings | `three_humans.ps1 -Format 3 -PlaySeconds 180` | sibling lookup test (any of the three) | PASS, identical; no sibling lookup ran in 3 min (they run in the sub_828EDC18 walk that failed 15 min into the reported match), so their guard is not rig-proven |
| r4-qm-guard-on | `coop_friend_versus.ps1 -OneVsOne` | `NHL_TEST_QM_BAD_SLOT=300`, site 4 | PASS, no desync; both copies log the site 4 guard and drop the slot -1 input |
| r5-qm-guard-off | the same with `NHL_QM_SLOT_GUARD=0` | `NHL_TEST_QM_BAD_SLOT=300` | the reports' crash: call to 0, guest lr 8313E6D4 (`crash-report.txt`) |
| r6-bagm | `bagm_rights_check.ps1` (offline Be a GM league, installed 32-team roster) | `NHL_TEST_CAREER_INIT_ZERO=1`, site 3 | PASS, no fatal; neither the career set-up nor site 3 runs there, so those two guards (and sites 1, 2, 5) are not rig-proven yet |
| fd-1 | `fantasy_draft_check.ps1` (new Season, installed 32-team roster, Fantasy Draft on, draft simmed) | canary | PASS: 32 teams, the draft ends, save screen, at most 29 skaters / 4 goalies a team (104 goalies), old table room intact |
| fd-5-30 | the same, `-Teams 30` on a copy without `_mods\db` (30 teams) | canary | PASS: 30 teams, at most 29 skaters / 4 goalies (111 goalies), intact |
| fd-3-rel0323 | the same, `-Baseline` on release 0.32.3 | — | the reports' crash in the draft: sub_82B792B8+0x9E |
| coop-1v1 | `coop_friend_versus.ps1 -OneVsOne` after the stage FD regeneration | — | PASS, no desync |

While stage FD was written, the two 16-byte row sites (82B80F9C `addi r9,r24,868`, 82B810F8 `addi r11,r24,898`) were
first moved as word indexes: those constants count 16-byte rows (868 × 16 = 13888). The quotas read memory past the
object, most CPU teams drafted no goalie and one drafted 32 into its 12-goalie list, over the next team's counts;
the league set-up then crashed in sub_82AEB198 (fd-1 before the fix). The rig's block check (`[fantasy-draft] test:
N teams' blocks`) is there for that.

## Open (not guarded)

- A custom-roster Versus match (one player, 6 reports): r25 / frame +112 corrupted; not reproduced.
- Roster summary guest stack overflow (82B6D330 / 82BD5E44).
- SDL audio host stream used after free (the buffer holds unrelated strings: UTF-16 "/api", "http"). The SDK's
  SDL driver touches its stream only in SDL's own callback under SDL's lock, and its close path destroys the
  stream after the device; no misuse found and no repro.
- GPU device lost (driver timeout), igvk64 / nvoglv64 driver crashes, and an overlay DLL (dasapaft: Overwolf /
  ReShade) in the stack: not in the game's code.
