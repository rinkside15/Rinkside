# Production log review — December 8, 2026

Uploads since 2026-12-04 19:00 (`/opt/nhl/match/reports`): 67 logs, 41 crash reports, the 1,000 retained sync
traces, and the relay journal (0.32.4-0.32.10). Branch `fix/crash-reports-2026-12-08` (from master `0a462f84`, v0.32.10).

## Desyncs

10 of 107 relay games split. In all 10, the copies whose C1 archive differed at the opening faceoff (record
~1450-1870) are exactly the copies that later fell out of step, including the "mid-match" ones. 5 of the 10 are after
0.32.7, so the height agreement (#273) did not end it. This is still the open opening-faceoff archive mismatch
([desync investigation](../../online/desync-investigation-2026-11-25.md)); nothing on this branch changes match
state. The uploaded `[faceoff-state]` lines come from different matches (different take ticks and goalie objects),
so no pair of copies of one match can be compared yet.

## Fixed on the branch

| Crash (reports) | Cause | Fix | Rig |
|---|---|---|---|
| Offline 32-team league on draft day (15 of 41: "0 of its 7 listeners callable" on the event log *0x83BDCAB0, then sub_82BB5D60, "side 1 has nobody on the ice", audio and sim calls to 0) | The draft board's rebuild from the year's picks (sub_82B4D060, reached from the CPU draft sub_82B6F488 through sub_82B57038) set the draft's team count back to 30 and sized the orders and the 7 rounds' tables for 30. The picks (sub_82B686C8) then wrote past those tables, over the next heap blocks. The 12-04 fantasy draft fix did not cover this | `gmc32_sites.py` stage K: sub_82B4D060's count and sub_82B4D278's limit become `GMC32(30, 32)` ([gmc-32-teams](../../online/gmc-32-teams.md#the-entry-draft)) | `bagm_rights_check.ps1 -Env "NHL_TEST_NEW_DRAFT=1;NHL_TEST_CPU_DRAFT=1;NHL_WATCH=4:4,30:4"`. Before the fix, the watch caught sub_82B686C8 writing guest 0x4 and 0x30, and the count ended at 30. After the fix there is no write and the count is 32. A plain `-Sim 120` run passes |
| Series query, call to 0 at lr 82AB4990 (0.32.8, the 12-04 guard in place) | The guard checked +280 and +284 before the calls, but the +280 refresh can clear +284 | sub_82AB4950 is re-implemented natively. Each method is checked just before its call, and a missing one answers false (`guard_patches.cpp`) | `NHL_TEST_GUARD_SITE=5` |

## Open

- Allocator 7 header (fixed address BDC60000) overwritten mid-match with 0x50-byte records (5 reports, 0.31-0.32.9,
  3-15 minutes into an offline match, often after several matches). `heap_guard.cpp` guards only free. The next
  allocation walk (sub_827136F8, lr 82713854) or alloc (sub_82716AF0, sub_82718F78) crashes. Rig:
  `bench_playnow.ps1 -Seconds 1500 -Env "NHL_WATCH=BDC60000:8"`.
- Online first faceoff with all-empty team data (C -36 ...), sub_833C6CC8 (1 report, 0.32.8).
- Single reports: script-guard sibling call to 0x20 (sub_82464908); GM Connected null call after league request -3
  (lr 83143BB0); sub_825AFA98 at match start in a 32-team league (3 reports, one player); Versus team select.
