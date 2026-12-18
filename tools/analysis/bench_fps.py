"""Summarize gameplay frame rate from a game log ([nhl-vk-fps] / [nhl-vk-hitch]).

    python tools/analysis/bench_fps.py <log> [--min-draws 1000] [--after-mark ingame]

[nhl-vk-fps] is logged once per second (fps, mean frame time, the longest frame
of that second, draws per frame). Seconds with fewer than --min-draws draws per
frame (menus, loading, cut scenes) are skipped so only on-ice play is counted.
With --after-mark, only lines after the first "[dev-pad] mark <text>" are used
(shared/diagnostics/dev_pad.cpp), so a scripted run can start measuring once play begins.

Prints average fps, the 1% and 5% low seconds, the median, how many seconds had
a frame over 1000/144 ms (a frame that would miss a 144 Hz refresh), per-frame
percentiles and jank (when the log has p50_ms/p99_ms/jank fields), and the
hitch count/worst hitch.
"""
import argparse
import re
import statistics

FPS_RE = re.compile(
    r"\[nhl-vk-fps\] fps=([\d.]+) frame_ms=([\d.]+) max_ms=([\d.]+) draws/frame=(\d+)")
PCT_RE = re.compile(r"frames_total=\d+ p50_ms=([\d.]+) p99_ms=([\d.]+) jank=(\d+)")
CP_RE = re.compile(r"cp_cpu_ms=([\d.]+)")
HITCH_RE = re.compile(r"\[nhl-vk-hitch\] frame_ms=([\d.]+) draws=(\d+)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--min-draws", type=int, default=1000)
    ap.add_argument("--after-mark", default=None)
    args = ap.parse_args()

    seconds, hitches, pcts, cps = [], [], [], []
    active = args.after_mark is None
    with open(args.log, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not active:
                if f"[dev-pad] mark {args.after_mark}" in line:
                    active = True
                continue
            m = FPS_RE.search(line)
            if m:
                fps, mean_ms, max_ms, draws = float(m[1]), float(m[2]), float(m[3]), int(m[4])
                if draws >= args.min_draws:
                    seconds.append((fps, mean_ms, max_ms, draws))
                    p = PCT_RE.search(line)
                    if p:
                        pcts.append((float(p[1]), float(p[2]), int(p[3]), fps))
                    c = CP_RE.search(line)
                    if c:
                        cps.append(float(c[1]))
                continue
            h = HITCH_RE.search(line)
            if h and int(h[2]) >= args.min_draws:
                hitches.append(float(h[1]))

    if not seconds:
        print("no gameplay seconds found")
        return
    fps = sorted(s[0] for s in seconds)
    n = len(fps)
    budget = 1000.0 / 144
    over = sum(1 for s in seconds if s[2] > budget)
    print(f"gameplay seconds: {n}  draws/frame median {statistics.median(s[3] for s in seconds):.0f}")
    print(f"fps avg {statistics.mean(fps):.1f}  median {statistics.median(fps):.1f}  "
          f"5% low {fps[int(n * 0.05)]:.1f}  1% low {fps[int(n * 0.01)]:.1f}  min {fps[0]:.1f}")
    print(f"seconds with a frame > {budget:.2f} ms (misses 144 Hz): {over} of {n} "
          f"({100.0 * over / n:.0f}%)  worst frame {max(s[2] for s in seconds):.1f} ms")
    if pcts:
        frames = sum(x[3] for x in pcts)
        jank = sum(x[2] for x in pcts)
        print(f"frame time: median {statistics.median(x[0] for x in pcts):.2f} ms  "
              f"p99 (median of seconds) {statistics.median(x[1] for x in pcts):.2f} ms  "
              f"worst-second p99 {max(x[1] for x in pcts):.2f} ms")
        print(f"jank frames (> 1.5x median): {jank} of ~{frames:.0f} "
              f"({100.0 * jank / max(frames, 1):.2f}%)")
    if hitches:
        print(f"hitches: {len(hitches)}  worst {max(hitches):.1f} ms")
    else:
        print("hitches: 0")
    if cps:
        print(f"command thread CPU per frame: median {statistics.median(cps):.3f} ms  "
              f"max second {max(cps):.3f} ms")


if __name__ == "__main__":
    main()
