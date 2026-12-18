# Test and launch speed

Three tracks, merged on `integrate/test-speed`. Details, raw runs and how to run
each: `documentation/workflows/launch-speed.md`, `documentation/workflows/test-speed-bench.md`, `documentation/workflows/test-speed-online.md`.
One PC (i7-8700K), both run locks held, timed by each track's agent.

| What | Before | After |
|---|---|---|
| Launch to the first menu, warm, A pressed at the language picker | 24.5 s | 21.9 s |
| Same, with `NHL_FAST_BOOT=4` (off by default) | 24.5 s | ~10.4 s |
| CPU bench, whole run (`scripts\e2e\bench_playnow.ps1`) | 364 s | 107-117 s |
| Two-copy Team Play match, 180 s of play (`scripts\e2e\otp_match.ps1`) | 430 s | 343 s |
| Two-copy match at the new default of 60 s of play | - | 229-239 s |

- The old launch figure (~55 s) was mostly the language picker: it showed on every
  launch, ignores START and moves on by itself only after ~30 s. It now shows only until a
  language is picked once.
- Launch: each mod overlay folder is listed once instead of a check per game file,
  and the generated branding files are reused across launches.
- Bench: every run of one build plays the same match (re-seeded each A tick), so
  `tools\analysis\bench_pair.py` compares builds over run means. Spread between runs of one
  build: ~1.2% on a quiet PC, 3-4% with other apps busy.
- Match: each step waits for the game or Blaze log instead of a fixed pause.

## Decisions for the user
1. Fast boot on by default? It runs the game clock 4x until the first menu, so the
   splash, the legal screen (~1.3 s instead of 5 s) and the title intro play fast.
   Decided 2026-11-12: no, it stays off by default.
2. Remember the language so the picker shows only on the first launch: decided yes
   and built, `shared/app/language.cpp` (see `documentation/workflows/launch-speed.md`, "The language picker").
3. Match test length: 60 s (quick, usually no stoppage) or 180 s (the old coverage).

## Known problems
- Versus two-copy runs: player 2 often gets "This game session is no longer
  available" right after joining (5 of 7 runs on 2026-11-04, the old script too).
  Cause unknown.
- Fast boot never sets the clock back with a profile that has not finished the
  first-run prompts: that profile gets the select-experience screen, not the main
  menu. A fix is written in the `ts-launch` worktree, uncommitted and untested.
- About 1 bench run in 15 parts from the others at tick ~94; `bench_pair.py`
  leaves such runs out.
- Fixed later (b4de311): "Connecting to the RinkSide servers" waited 20 s on every
  online sign-in. The cause is in `documentation/workflows/test-speed-online.md`.

## Not done
- The merged build has not been timed: that needs a quiet PC.
- The bench track had no independent check; the launch check was stopped early.
- `bench_playnow.ps1`'s fast path writes English to the copied profile's `language.txt`,
  so it no longer sits out the picker's ~30 s (`-Classic` still does).
- The launch times stop at the first-run screen; the main menu with a finished
  profile has not been timed cleanly.
