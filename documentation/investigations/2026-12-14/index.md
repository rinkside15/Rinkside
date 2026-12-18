# Production log review — December 14, 2026

Uploads since 2026-12-08 20:00 (`/opt/nhl/match/reports`): 84 logs, 62 crash reports, the 1,000 retained sync traces
and the relay journal (938 relay games, 0.32.10-0.33.3). Branch `fix/prod-logs-2026-12-14` (from master `c1c5d95f`).

## Desyncs

21 of 938 relay games had a copy out of step. In 19, the copies whose C1 archive differed at the opening faceoff
(record ~1100-1870, 32-166 bytes: player records +0x21..+0x2D, the 00<>02 swaps at +3E1B..+3E5F, floats from +3F01)
are exactly the copies that later fell out of step and were lag-kicked. 2 games (7570, 7587) split late only; games
7808/7817/7819 had a 166-byte opening mismatch on slot 1 that the archive agreement repaired (no split).

New evidence (1emil's log, game 7754, his copy one of the minority slots 0/2/9, Club Rules on, 12 humans): his height
scales differed from the first copy's for 24 of 38 objects, CPU skaters included, and not as a permutation within a
team. So the minority copy had **different players behind the same objects**, not one wrong human: agreement loads the
first copy's archive and height scales, but the players' ratings are not in the archive, so the copy still parts.
Every Club Rules match logged holds each human to the roster player of the position in his CreatedPlayer record
(`sub_832170E0` -> `sub_83147D20`), which often differs from his lineup entry's position (also in matches that did not
split), so that mismatch alone is not the cause. Root cause still open: it needs two copies' logs of one split match
(only one uploaded so far).

**Logging for next time** (on this branch): every Team Play copy's sync trace (uploaded automatically at match end,
`reports/desync/`) is now version 2 and carries the copy's identity: Blaze game id, slot, starting input record
index, release, each object's player height and both teams' raw team data. `desync_compare.py --game <id> reports/desync/`
then shows which copies had different players or team data, without any player sending a log. The `[sync-check]` /
`[sync-vote]` lines carry the game id, record index and unix ms, and list every player's record values, and `[chat] in a
game` logs the game id, so logs pair without clock alignment. Rig: `otp_match.ps1` PASS (digests identical from
kickoff, 0 sync records differed), traces from both copies identical in identity; a trace altered by one height and one
team-data word is flagged by the tool.

## Fixed on the branch

| Crash (reports) | Cause | Fix | Rig |
|---|---|---|---|
| SDL audio thread `SDLAudioP*` access violation 1-11 s after an output device changed (7 players, 0.32.10-0.33.2) | SDL snapshot 8bf3b7215 walks a freed logical device when devices disconnect / the default moves | `tools/sdk/sdl3-audio-device-fixes.patch` (4 upstream SDL fixes), applied by `setup_sdk.ps1` step 2c | `tools/e2e/audio_device_switch_test.ps1` (no local repro before; patched: 131 switches + 94 removals PASS) |
| Versus team select, call to 0 at lr 82A2FA8C (ChrisThorburn x4, HarryRice x2, 0.32.15-0.33.2) | The front-end service cached on entry (slot 112) has no +32; the 0.29.1 null-service guard never fired | Guard site 7: the live service from u32[0x83B6DD58] if whole, else the call answers false (set-up goes on) | `tools/e2e/guard_sites_e2e.ps1` |
| Allocation walk call to 0 at lr 82713854 / 82713774 (colee7231 + duraglazer, both copies of game 7774's next match) | An in-match write over allocator 7's header (BDC60000) on both copies of game 7774 (`[heap] allocator 7 ... corrupt vtable`); free was guarded, alloc not | Guard site 8: a corrupt allocator answers no block, the walk asks the next | `guard_sites_e2e.ps1` |
| Script value pop, call to 0x20 at lr 82464948 (rydog51 x2, Slavis, calguy98) | The value the guarded push skipped was popped by an unguarded copy of the pop | `sub_82464908` and `sub_82464968` get the same vtable checks (`shared/runtime/script_stack_guard.cpp`) | `guard_sites_e2e.ps1` run 1 (no false positive) |
| Offline 32-team league draft, call to 0 at lr 82BD259C (perellzy x2, selectahpat x2, c_lef) | Same missing team source as guard site 1, one call later | Guard site 6: the count stays 2, the function's own value for ids >= 20001 | none on the draft screen (NHL_TEST_GUARD_SITE=6 forces the path) |

## Open

- Offline 32-team leagues already broken by the pre-#302 draft bug keep crashing (c_lef played 0.32.4): "side N has
  nobody on the ice" then audio-engine AVs (sub_82589C90/825896D0/825866E8), sub_830670E0, and smeeerms' 8.4 MB
  league save crashing 4 times at load in the allocator (sub_82716AF0). Needs the saves to repair them.
- Allocator 7 writer: the 0x50-byte records (NaN floats, counter 0x13A, BDCF0000) are written deterministically on all
  copies mid-match. Rig: `bench_playnow.ps1 -Seconds 1500 -Env "NHL_WATCH=BDC60000:8"`.
- GPU device lost (jaZz134, Barkov x3, BayStBully, Screlex amdvlk): submit fails, the swapchain can't be rebuilt,
  abort. Driver/TDR side; would need device-loss recovery in the SDK.
- Singles: sub_825AFA98 at match start (flykessel, mazri__, ItsNova), GM Connected after league request -3 (possumO x2,
  lr 83143BB0), sub_828B8520 joining Play a Friend (dafzz04, WARRIOR25), quackeysack sub_8336A570 (0.33.3).
