"""Summarize the probe's rolling R3 lines (NHL_PROBE=1, online/client/diagnostics/probe.cpp) from a game log.

    python tools/analysis/probe_ticks.py <log> [--after-mark ingame] [--until-mark done] [--skip 1]

The probe logs "[probe] last 300 A ticks: A ms n= mean= p95= p99= max=; B ms ...;
pass ms ...; frames/pass ...; index N" every 300 A ticks. Only windows logged between
the two dev-pad marks count; --skip drops the first windows after the start mark,
since the first one still holds ticks from before it. Means are n-weighted and exact.
Percentiles of the whole run cannot be rebuilt from window percentiles, so p95/p99 are
given as the median and the worst window value.
"""
import argparse
import re
import statistics

SERIES = ("A ms", "B ms", "pass ms", "frames/pass")
WINDOW_RE = re.compile(r"\[probe\] last \d+ A ticks: (.*)")
STAT_RE = re.compile(
    r"(A ms|B ms|pass ms|frames/pass) n=(\d+) mean=([\d.]+) p95=([\d.]+) p99=([\d.]+) max=([\d.]+)")


def windows(lines, after_mark=None, until_mark=None, skip=1):
    out, active = [], after_mark is None
    for line in lines:
        if not active:
            active = f"[dev-pad] mark {after_mark}" in line
            continue
        if until_mark and f"[dev-pad] mark {until_mark}" in line:
            break
        m = WINDOW_RE.search(line)
        if m:
            out.append({s[0]: tuple(map(float, s[1:])) for s in STAT_RE.findall(m.group(1))})
    return out[skip:]


def summarize(wins):
    res = {}
    for name in SERIES:
        rows = [w[name] for w in wins if name in w and w[name][0] > 0]
        if not rows:
            continue
        n = sum(r[0] for r in rows)
        res[name] = {
            "windows": len(rows), "n": int(n),
            "mean": sum(r[0] * r[1] for r in rows) / n,
            "p95_med": statistics.median(r[2] for r in rows), "p95_max": max(r[2] for r in rows),
            "p99_med": statistics.median(r[3] for r in rows), "p99_max": max(r[3] for r in rows),
            "max": max(r[4] for r in rows),
        }
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--after-mark", default="ingame")
    ap.add_argument("--until-mark", default="done")
    ap.add_argument("--skip", type=int, default=1)
    args = ap.parse_args()
    with open(args.log, encoding="utf-8", errors="replace") as f:
        res = summarize(windows(f, args.after_mark, args.until_mark, args.skip))
    if not res:
        print("no [probe] windows in range")
        return
    for name, s in res.items():
        print(f"{name:12s} windows={s['windows']} n={s['n']} mean={s['mean']:.3f} "
              f"p95 med/max={s['p95_med']:.3f}/{s['p95_max']:.3f} "
              f"p99 med/max={s['p99_med']:.3f}/{s['p99_max']:.3f} max={s['max']:.3f}")


if __name__ == "__main__":
    main()
