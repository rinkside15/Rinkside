#!/usr/bin/env python3
"""Sim CPU per live-play tick from the probe's digest CSVs (NHL_PROBE=1, probe_digest_<pid>.csv).

    python tools/analysis/bench_pair.py run.csv                             one run's mean
    python tools/analysis/bench_pair.py r1.csv r2.csv ...                   same-state check, spread of runs
    python tools/analysis/bench_pair.py a1.csv a2.csv ... --vs b1.csv ...   build B against build A

Each row is one A tick: its A time (a_us: AI0 + AI1 + Physics, wall) and whether it was live
play (sim_pass.h). Every run's window starts at its first live tick (the opening faceoff) and
holds --ticks A ticks (live and stoppage); only live ticks count.

With several runs, only the live ticks whose full state hash (the digest's "all") is the same
in every run count, so every run is timed on the same game states and the match's content
drops out (scripts/e2e/bench_playnow.ps1 pins the match). What is left is the PC's run-to-run
noise, which drifts over seconds and does not average out inside one run, so the interval for
B - A comes from the spread of the run means (Welch t), not from the ticks
(documentation/workflows/test-speed-bench.md).
"""
from __future__ import annotations

import argparse
import math
import statistics

# Two-sided 95% t quantiles for 1-20 degrees of freedom; 2.04 past that (df 30 is 2.042).
T95 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228,
       2.201, 2.179, 2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093, 2.086]


def t95(df):
    return T95[max(1, int(df)) - 1] if df < 21 else 2.04


def load(path):
    """[(all hash, a_ms, live)] in tick order."""
    rows, cols = [], None
    with open(path) as f:
        for line in f:
            p = line.strip().split(",")
            if line.startswith("index"):
                cols = {c: i for i, c in enumerate(p)}
            elif cols and line.strip() and not line.startswith("#") and len(p) >= len(cols):  # else cut short
                rows.append((p[cols["all"]], int(p[cols["a_us"]]) / 1000, p[cols["live"]] == "1"))
    if cols is None or "a_us" not in cols:
        raise SystemExit(f"{path}: no a_us/live columns (a probe build from before bench_pair)")
    return rows


def window(rows, ticks):
    first = next((i for i, r in enumerate(rows) if r[2]), None)
    if first is None:
        raise SystemExit("no live-play tick")
    return rows[first:first + ticks] if ticks else rows[first:]


def summary(name, rows):
    a = [r[1] for r in rows if r[2]]
    print(f"{name}: {len(a)} live of {len(rows)} ticks; A mean {statistics.fmean(a):.3f} ms; "
          f"p50 {statistics.median(a):.3f}")


def same_match(names, runs):
    """The largest group of runs in the same state on every tick of the window, if it has two
    runs or more; else all of them. Now and then a run parts from the others by a tick at a
    milestone restore (documentation/workflows/test-speed-bench.md); comparing all runs would then keep only the
    ticks before it."""
    n = min(len(r) for r in runs)
    groups = {}
    for i, r in enumerate(runs):
        groups.setdefault(tuple(t[0] for t in r[:n]), []).append(i)
    best = max(groups.values(), key=len)
    if len(best) < 2 or len(best) == len(runs):
        return list(range(len(runs)))
    for i in range(len(runs)):
        if i not in best:
            print(f"left out, a different match from the others: {names[i]}")
    return best


def common(runs):
    """Indices of the live ticks in the same state in every run."""
    n = min(len(r) for r in runs)
    same = [len({r[i][0] for r in runs}) == 1 for i in range(n)]
    first_diff = same.index(False) if False in same else None
    print(f"same state in every run: {sum(same)} of {n} ticks"
          + (f" (first different at tick {first_diff}, {first_diff / 30:.1f} s)" if first_diff is not None else ""))
    ticks = [i for i in range(n) if same[i] and runs[0][i][2]]
    if len(ticks) < 30:
        raise SystemExit("too few live ticks in the same state")
    return ticks


def means_on(runs, ticks):
    return [statistics.fmean(r[i][1] for i in ticks) for r in runs]


def spread(runs):
    ticks = common(runs)
    means = means_on(runs, ticks)
    m, sd = statistics.fmean(means), statistics.stdev(means)
    print(f"{len(ticks)} live ticks: run means {' '.join(f'{x:.3f}' for x in means)}; "
          f"mean {m:.3f} ms, sd {100 * sd / m:.2f}% of it")


def compare(a_runs, b_runs):
    ticks = common(a_runs + b_runs)
    ma, mb = means_on(a_runs, ticks), means_on(b_runs, ticks)
    print(f"{len(ticks)} live ticks; A runs {' '.join(f'{x:.3f}' for x in ma)}; "
          f"B runs {' '.join(f'{x:.3f}' for x in mb)}")
    a = statistics.fmean(ma)
    d = statistics.fmean(mb) - a
    if len(ma) < 2 or len(mb) < 2:
        print(f"B - A = {d:+.3f} ms = {100 * d / a:+.2f}% of A's {a:.3f} ms (no interval: two runs a side needed)")
        return
    va, vb = statistics.variance(ma) / len(ma), statistics.variance(mb) / len(mb)
    df = (va + vb) ** 2 / (va ** 2 / (len(ma) - 1) + vb ** 2 / (len(mb) - 1)) if va + vb else 1e9
    h = t95(df) * math.sqrt(va + vb)
    print(f"B - A = {d:+.3f} ms +- {h:.3f} (95%, Welch t, df {df:.1f}) = {100 * d / a:+.2f}% +- {100 * h / a:.2f}% "
          f"of A's {a:.3f} ms")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv", nargs="+", help="runs (of build A with --vs)")
    ap.add_argument("--vs", nargs="+", default=[], help="runs of build B")
    ap.add_argument("--ticks", type=int, default=0, help="A ticks from the first live tick (default: all)")
    args = ap.parse_args(argv)
    names = args.csv + args.vs
    runs = [window(load(p), args.ticks) for p in names]
    for p, rows in zip(names, runs):
        summary(p, rows)
    if len(runs) >= 2:
        keep = same_match(names, runs)
        a_runs = [runs[i] for i in keep if i < len(args.csv)]
        b_runs = [runs[i] for i in keep if i >= len(args.csv)]
    else:
        a_runs, b_runs = runs, []
    if args.vs:
        if not a_runs or not b_runs:
            raise SystemExit("no A and B runs in the same match")
        compare(a_runs, b_runs)
    elif len(a_runs) >= 2:
        spread(a_runs)


if __name__ == "__main__":
    main()
