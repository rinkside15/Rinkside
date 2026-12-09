"""Find stutter in a per-frame log written with NHL_FRAME_CSV=<file>.

    python tools/analysis/frame_spikes.py <frames.csv> [--min-draws 1000] [--ratio 2.0]

A spike is a frame longer than --ratio times the median of the 120 frames
around it. Prints how many spikes there were, how long they were, and the
gaps between them, so a regular period (for example a hitch every 3 s) shows
up as one dominant gap.
"""
import argparse
import bisect
import collections
import csv
import statistics


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("--min-draws", type=int, default=1000)
    ap.add_argument("--ratio", type=float, default=2.0)
    ap.add_argument("--list", type=int, default=20, help="spikes to list")
    args = ap.parse_args()

    rows = []
    with open(args.csv, newline="") as f:
        for r in csv.DictReader(f):
            if int(r["draws"]) >= args.min_draws:
                rows.append((float(r["t_ms"]), float(r["frame_ms"]), int(r["draws"])))
    if len(rows) < 240:
        print(f"only {len(rows)} gameplay frames; nothing to analyze")
        return

    ms = [r[1] for r in rows]
    window = sorted(ms[:120])
    spikes = []
    for i, (t, m, d) in enumerate(rows):
        # Keep a sorted 120-frame window centered on frame i.
        lo, hi = i - 60, i + 60
        if lo > 0 and hi < len(ms):
            window.pop(bisect.bisect_left(window, ms[lo - 1]))
            bisect.insort(window, ms[hi - 1])
        med = window[len(window) // 2]
        if m > args.ratio * med:
            spikes.append((t, m, med, d))

    secs = (rows[-1][0] - rows[0][0]) / 1000.0
    print(f"{len(rows)} gameplay frames over {secs:.1f} s, median {statistics.median(ms):.2f} ms, "
          f"p99 {sorted(ms)[int(len(ms) * 0.99)]:.2f} ms, max {max(ms):.2f} ms")
    print(f"{len(spikes)} spikes (> {args.ratio}x local median), {len(spikes) / secs:.2f} per second")
    if not spikes:
        return
    print(f"spike frame time: median {statistics.median(s[1] for s in spikes):.2f} ms, "
          f"max {max(s[1] for s in spikes):.2f} ms")
    # Neighboring frames of one hitch count as one event.
    events = [spikes[0]]
    for s in spikes[1:]:
        if s[0] - events[-1][0] > 50:
            events.append(s)
    gaps = [(b[0] - a[0]) / 1000.0 for a, b in zip(events, events[1:])]
    if gaps:
        buckets = collections.Counter(round(g * 4) / 4 for g in gaps)
        print(f"{len(events)} events; gaps between them (0.25 s buckets, most common first):")
        for g, n in buckets.most_common(8):
            print(f"  {g:6.2f} s  x{n}")
    print("first spikes (t s, frame ms, local median ms, draws):")
    for t, m, med, d in spikes[: args.list]:
        print(f"  {t / 1000:8.2f}  {m:7.2f}  {med:5.2f}  {d}")


if __name__ == "__main__":
    main()
