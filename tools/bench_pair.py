#!/usr/bin/env python3
"""Sim CPU per live-play tick from the probe's digest CSVs (NHL_PROBE=1, probe_digest_<pid>.csv).

    python tools/bench_pair.py run.csv                    one run's mean
    python tools/bench_pair.py a.csv b.csv                both, then b against a tick by tick
    python tools/bench_pair.py r1.csv r2.csv r3.csv ...   each, then the spread between runs

Each row is one A tick: its A time (a_us: AI0 + AI1 + Physics) and whether it was live play
(sim_pass.h). Every run's window starts at its first live tick (the opening faceoff) and
holds --ticks A ticks (live and stoppage); only live ticks count.

Paired: the two runs are lined up from their first live tick, and a tick is paired when its
full state hash (the digest's "all") is the same in both, i.e. the two builds did the same
work on the same game state. The difference b - a is then free of the match-content noise
an unpaired comparison carries. Confidence intervals use batch means (batches of --batch
live ticks), since neighbouring ticks' times are correlated.
"""
from __future__ import annotations

import argparse
import math
import statistics


def load(path):
    """[(all hash, a_ms, live)] in tick order."""
    rows, cols = [], None
    with open(path) as f:
        for line in f:
            p = line.strip().split(",")
            if line.startswith("index"):
                cols = {c: i for i, c in enumerate(p)}
            elif cols and line.strip() and not line.startswith("#"):
                rows.append((p[cols["all"]], int(p[cols["a_us"]]) / 1000, p[cols["live"]] == "1"))
    if cols is None or "a_us" not in cols:
        raise SystemExit(f"{path}: no a_us/live columns (a probe build from before bench_pair)")
    return rows


def window(rows, ticks):
    first = next((i for i, r in enumerate(rows) if r[2]), None)
    if first is None:
        raise SystemExit("no live-play tick")
    return rows[first:first + ticks] if ticks else rows[first:]


def ci95(values, batch):
    """Mean and 95% half-width from batch means."""
    m = statistics.fmean(values)
    means = [statistics.fmean(values[i:i + batch]) for i in range(0, len(values) - batch + 1, batch)]
    if len(means) < 2:
        return m, float("nan")
    return m, 1.96 * statistics.stdev(means) / math.sqrt(len(means))


def summary(name, rows, batch):
    a = [r[1] for r in rows if r[2]]
    m, h = ci95(a, batch)
    print(f"{name}: {len(a)} live of {len(rows)} ticks; A mean {m:.3f} ms +- {h:.3f} ({100 * h / m:.1f}%, 95%, "
          f"within the run); p50 {statistics.median(a):.3f}")
    return m


def paired(a, b, batch):
    n = min(len(a), len(b))
    same = [i for i in range(n) if a[i][0] == b[i][0]]
    first_diff = next((i for i in range(n) if a[i][0] != b[i][0]), None)
    both = [i for i in same if a[i][2] and b[i][2]]
    print(f"paired: {len(same)} of {n} ticks in the same state"
          + (f" (first different at tick {first_diff}, {first_diff / 30:.1f} s)" if first_diff is not None else ""))
    if len(both) < 2 * batch:
        print("paired: too few live ticks in the same state")
        return
    d = [b[i][1] - a[i][1] for i in both]
    ma = statistics.fmean(a[i][1] for i in both)
    md, h = ci95(d, batch)
    print(f"paired: {len(both)} live ticks; b - a = {md:+.3f} ms +- {h:.3f} (95%) = {100 * md / ma:+.2f}% "
          f"+- {100 * h / ma:.2f}% of a's {ma:.3f} ms")
    print("paired precision by window (95% half-width, % of a):")
    for w in (300, 600, 900, 1200, 1800, 2700, 3600):
        if w <= len(d):
            _, hw = ci95(d[:w], batch)
            print(f"  {w:5d} live ticks ({w / 30:4.0f} s live): +-{100 * hw / ma:.2f}%")


def spread(runs, batch):
    print("between runs (sd of the run means, % of their mean) by window:")
    shortest = min(sum(r[2] for r in rows) for rows in runs)
    for w in (300, 600, 900, 1200, 1800, 2700, 3600):
        if w > shortest:
            break
        means = [statistics.fmean([r[1] for r in rows if r[2]][:w]) for rows in runs]
        m = statistics.fmean(means)
        sd = statistics.stdev(means)
        print(f"  {w:5d} live ticks: means {' '.join(f'{x:.3f}' for x in means)}; sd {100 * sd / m:.2f}%")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv", nargs="+")
    ap.add_argument("--ticks", type=int, default=0, help="A ticks from the first live tick (default: all)")
    ap.add_argument("--batch", type=int, default=30, help="live ticks per batch for the intervals")
    args = ap.parse_args(argv)
    runs = [window(load(p), args.ticks) for p in args.csv]
    for p, rows in zip(args.csv, runs):
        summary(p, rows, args.batch)
    if len(runs) == 2:
        paired(runs[0], runs[1], args.batch)
    if len(runs) >= 3:
        spread(runs, args.batch)


if __name__ == "__main__":
    main()
