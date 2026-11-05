# Launch speed

How long the game takes from start to a usable main menu, where that time goes, and
what changed on `exp/launch-speed`.

## How it is measured

`scripts\launch_time.ps1` boots a build and plays a player's part with the scripted pad:
it presses A at the language picker and START from the legal screen on. It stops at the
main menu. `tools\launch_time.py` then reads these times from the log:

- start -> module launch
- start -> language picker
- picker wait (how long the script took to press A)
- start -> press-start title
- start -> main menu (the first second with 85 or more draws per frame)

The screens are found from `NHL_LOG_ASSET_OPENS` lines.

Each "fresh" run starts with empty cache and user folders. That is a first launch: the
new profile's first screen after START is the hospitality "select experience" screen,
and that screen counts as the menu here. A "warm" run is a later launch on the same
folders. Every run held both PC locks. The CPU load before each batch was 1-16 %.

### The old numbers measured the wrong thing

The old script (and `bench_playnow.ps1`'s fixed 40 s wait) pressed only START. The
first boot screen is a language picker. It ignores START and moves on by itself after
about 30 s. So the ~43 s "start -> title" and the ~55 s "start -> menu" were mostly
that timeout. A player presses A and is at the menu in about 24 s.

Test scripts that boot the game can save about 30 s per copy by pressing A at the picker.
See "For the test runs" below.

## Where the time goes

Warm launch of the unchanged build, about 24.5 s in total:

| Phase | Time | What happens |
|---|---|---|
| start -> module launch | 4.4 s | Vulkan and swapchain (~0.7 s), XEX load (~0.25 s), redrawing 103 menu logos (1.7 s), mounting the `_mods` overlay (~0.3-1 s) |
| module -> language picker | 5.7 s | pipeline storage (0.6 s), boot data (0.5 s), then ~4.5 s of frontend UI files, one every 4-6 frames |
| picker | ~1 s | waits for A |
| legal screen | 5.3 s | `nhlng.db` opens in 0.5 s, then the screen waits |
| title | ~5 s | animation before it takes START |
| START -> main menu | ~2 s | menu loading |

None of the boot screens after module launch is CPU-bound. A whole-process sampler and a
wait trace (guest Sleep and Wait calls, totalled per caller) showed this:

- Every game thread is waiting, except the render thread. The render thread spins on
  GPU ring-buffer space because the frame rate is uncapped. Capping the frame rate at
  60, or using the game's own interval, does not change the boot times.
- The frontend loader posts one job per file. A worker loads the file in under 1 ms.
  The game's main loop (fixed 60 Hz, it sleeps 1 ms until the next tick is due) only
  posts the next job some frames later. That gives the ~65-100 ms between UI files.
- The legal screen and the title intro are timed on the same clock.

So most of the boot is the game waiting on its own clock. On an Xbox 360 it waits the
same way. Only two kinds of change make it faster:

- remove host-side work before module launch (pure speedups);
- run the guest clock faster (players can see this, so it is an option).

## What changed

Pure speedups, on by default:

1. **Generated branding files are reused** (`src/branding_assets.cpp`). The 103 menu
   logos and the other generated archives used to be redrawn on every launch, which
   took ~1.7 s. They are now kept under `<cache_root>\generated` with a stamp listing
   every input: the exe, the `NHL_BRANDING_SKIP` switch, every game file read, every
   file written, and each file's size and write time. A launch whose stamp matches
   reuses the files. The menu notification follows the last ranked game, so it is still
   written on every launch.
2. **The `_mods` overlay is listed once per folder** (`src/loose_tree_device.cpp`).
   Mounting used to stat every one of the ~45,000 game files in each overlay. Each
   folder's overlay copy is now listed once and looked up by name. Warm mount time went
   from ~0.6 s to ~0.26 s, and the counts are the same (2701 replaced, 7477 added).

Option, off by default:

3. **Fast boot** (`src/fast_boot.cpp`, `NHL_FAST_BOOT=<speed>`, e.g. 4). It sets the
   SDK guest time scalar from module launch until the main menu background opens, then
   sets it back to 1.

## Results

Wall time from process start, in seconds, measured with the new script (batch logs
`batchQ`, `batchR` and `batchS` in the ts-launch folder):

| Build | Run | Module | Picker | Title | Main menu |
|---|---|---|---|---|---|
| unchanged | fresh | 4.4 | 10.2 | 16.4 | 23.6 |
| unchanged | warm | 4.5 / 4.3 | 10.1 / 10.1 | 16.4 / 16.3 | 24.6 / 24.5 |
| this branch | fresh | 3.8 | 9.6 | 15.8 | 23.0 |
| this branch | warm | 1.7 / 1.8 | 7.4 / 7.4 | 13.6 / 13.6 | 21.8 / 21.9 |
| this branch, `NHL_FAST_BOOT=4` | fresh | 3.9 | 6.2 | 8.0 | 12.0 |
| this branch, `NHL_FAST_BOOT=4` | warm | 1.9 / 1.7 | 4.3 / 4.1 | 5.8 / 5.9 | 10.0 / 10.8 |

- **Default build, warm:** 24.5 -> 21.9 s (-11 %). The defaults do **not** reach the
  halving target. What is left after module launch is the game's own clock.
- **With fast boot x4, warm:** 24.5 -> ~10.4 s (-58 %). This meets the target, but
  only behind an option.

## Checked

- Boot to the main menu: the menu screenshots match the unchanged build. At most 0.01 %
  of pixels differ by more than 40 levels, for both the warm main menu and the fresh
  select-experience screen, with and without fast boot.
- The boot loads the same 571 files with the same sizes in the unchanged build, the
  default build and the fast-boot build.
- Play Now on all three builds reached gameplay, and the ice and HUD render normally.
  The only error in each log is the existing `ResolvePath(update:\)` error.
- No match probe digests were compared, for two reasons. The default changes serve the
  same files (checked above). Fast boot is off by default and ends before the main menu.

## Options for the user to decide

- **Fast boot (`NHL_FAST_BOOT`).** For as long as it is on, everything the guest times
  runs faster:
  - the clouds on the RinkSide splash;
  - the language picker's auto-advance (x4 gives about 7.5 s instead of 30 s);
  - the legal screen (about 1.3 s instead of 5 s);
  - the title's intro animation.

  The guest clock also ends up about 25 s (at x4) ahead of real time. This is
  harmless for offline play. Online play was not tested with it.

  It is an environment variable only. A launcher or settings switch would need wiring
  (for example a `fast_boot` key in `renderer/core/nhl_settings.h`, like `fps_cap`).
- **Skip the language picker (not built).** It shows on every launch with the current
  profile. Remembering the choice, or confirming it automatically, would save the
  player's press. It is player-visible.

## Not done / next

- **Online "connecting to the RinkSide servers" waits 20 s for nothing.** This was found
  in an existing two-copy run's log (`D:\rinkside-wt\exp\results\e2\a1\nhllegacy_p1.log`),
  not in a new run. When the player goes online, the game sends
  `XMsgStartIORequest(app 0xFC, msg 0x0005000F)`. The SDK logs "Unimplemented XLIVEBASE
  message" and leaves the request pending. The game times out after exactly 20.1 s and
  then carries on connecting.

  Completing that message at once, in the `[online]` import hooks, should remove the
  20 s from every online launch. This is unverified: it needs the local Blaze setup
  (`scripts\online_test.ps1`) to test, which this run did not set up.
- `bench_playnow.ps1` sleeps a fixed 40 s and `otp_match.ps1` uses fixed pauses. With
  A at the picker and polling for the title, as `launch_time.ps1` now does, each boot
  in those scripts would be ~30 s shorter.
- Before module launch, ~1.2 s (warm) remain: Vulkan device and swapchain creation, and
  the XEX load. Making shader storage non-blocking might save ~0.6 s after module
  launch. Neither was tried.
