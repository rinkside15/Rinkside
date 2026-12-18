# Fast CPU benchmark

`scripts\e2e\bench_playnow.ps1` measures the sim's CPU per live-play tick (A time: AI0 + AI1 +
Physics, from the probe's digest CSV). The default is now the fast path; `-Classic` is the
old script (fixed waits, fresh pipeline cache, 15 s settle, 180 s window).

## What the fast path does

- Waits on game state, polled every 0.5 s, not fixed sleeps: draw counts for the title and
  main menu, `[det]` log lines for the match load and the first A tick, the digest's live
  flag for the opening faceoff. Menu buttons are pressed every 1.5 s until the next state.
- Reuses a warm pipeline cache (`out\bench\cache-warm`); `-FreshCache` for stutter tests.
- Plays the same match every run: `NHL_DET_RNGSEED`, `NHL_DET_TICKCLOCK`, `NHL_DET_CAMGATE`
  and `NHL_DEV_BENCHSEED=<-Seed>` (shared/diagnostics/dev_bench_seed.cpp). The last re-seeds the main RNG at
  the start of every A tick from the seed and the tick number, and sets the gameplay seed at
  the first A tick, so B ticks (whose count follows the frame rate) cannot change what the
  sim draws. Without `NHL_DET_CAMGATE`, runs parted after ~45 s at a stoppage.
- Skips the intro with A on fixed A ticks (dev pad `tick <n> A`, held by sim tick count),
  then measures from the first live tick for `-Seconds` (default 20 s = 600 A ticks; seed 1
  has 533 live ticks in that window and a long stoppage right after).
- Prints `game CPU`, other processes' CPU over the window, and the A mean (tools/analysis/bench_pair.py).

Needs a profile template (`out\bench\profile-template`) and a probe build (`a_us`,`live`
columns in the digest CSV).

## Numbers (i7-8700K, one build, 2026-11-04)

| | whole run | window | A mean per live tick |
|---|---|---|---|
| classic (k1, k2) | 364 s | 180 s | 9.56, 10.73 ms (k2: Discord and Chrome busy) |
| fast, 20 s (d1, d2, g1-g3) | 107-117 s | 20 s | 10.42, 10.43; 12.13, 12.56, 13.14 (busy PC) |
| fast, 60 s (w1-w3, c1, c2, f3) | 152-156 s | 60 s | 10.43 10.55 9.96 10.22 9.80 10.87 |

Eight fast runs on identical states (w1-w3, c1, c2, f3, d1, d2): mean 10.33 ms, sd 3.3%;
the classic pair's mean is 10.15 ms. They agree within that noise.

Boot to main menu is ~58 s of the ~110 s (the title takes START only once boot loading ends,
~45 s in); the menus take ~30 s; the window and teardown the rest.

## Precision

Identical runs are timed on identical game states (bench_pair.py checks the full state hash
per tick), yet their means still differ by 1-4% (sd 1.2% for three runs on a quiet PC, 3-4%
with Discord or Chrome busy). The noise is slow drift of the PC, not tick-to-tick scatter, so
a longer window does not shrink it (sd 3.0-3.1% at 10, 20 and 34 s of live play) and a
per-tick paired interval understates it. Intervals for B - A therefore come from run means:

| sd of run means | 3 runs a side | 5 | 10 |
|---|---|---|---|
| 1.2% (quiet) | +-2.7% | +-1.8% | +-1.1% |
| 2.0% | +-4.5% | +-2.9% | +-1.9% |

About +-1% needs a quiet PC and ~10 runs a side (~20 min a side). Close Discord, browsers
and Task Manager first; the bench prints other processes' CPU so busy runs can be dropped.

## Comparing two builds

    powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot <game> -Exe <A exe> -Tag a1   (x N)
    powershell -File scripts\e2e\bench_playnow.ps1 -GameRoot <game> -Exe <B exe> -Tag b1   (x N)
    python tools\analysis\bench_pair.py out\bench\a*\probe_digest_*.csv --vs out\bench\b*\probe_digest_*.csv

Alternate A and B runs so drift hits both. The tool keeps only ticks in the same state in
every run, leaves out a run that played a different match (about one in fifteen parts by a
tick during the intro skip), and prints B - A with a Welch-t 95% interval.

## Not done

- No boot-to-match quick start hook; the menus are driven by state polling instead.
- Sim faster than real time: not tried. The sim runs on the 30 Hz tick clock; running it
  unthrottled would also change B-tick counts and cache behaviour, so it needs its own check.
