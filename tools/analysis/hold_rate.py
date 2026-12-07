"""Sim rate of each game copy while one player's uplink is held (L4/L5 rig runs).

The probe digest (NHL_PROBE=1, probe_digest_<pid>.csv) has one row per A tick (2 sim frames)
and no times; the game flushes it every 30 rows. `tail` stamps every new row with the wall
clock as it appears. `report` finds the holds in the relay's tick log (NHL_DEDICATED_TICKLOG:
a run of Empty entries, kind 1, for one slot during play) and gives each copy's sim frames per
second across each hold, from the flushes just before its start and just after its end.

  py tools/analysis/hold_rate.py tail <samples.csv> <seconds> <copy dir> [<copy dir> ...]
  py tools/analysis/hold_rate.py report <samples.csv> <tick-*.jsonl> [--min-ticks 15]
"""
import csv
import glob
import json
import os
import sys
import time

FRAMES_PER_ROW = 2


def tail(out, seconds, dirs):
    pos = {}
    end = time.time() + seconds
    with open(out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["wall_ms", "copy", "index"])
        while time.time() < end:
            for copy, d in enumerate(dirs, 1):
                files = glob.glob(os.path.join(d, "probe_digest_*.csv"))
                if not files:
                    continue
                path = max(files, key=os.path.getmtime)
                with open(path, "rb") as g:
                    g.seek(pos.get(path, 0))
                    data = g.read()
                cut = data.rfind(b"\n") + 1  # leave a half-written row for the next poll
                pos[path] = pos.get(path, 0) + cut
                now = int(time.time() * 1000)
                for line in data[:cut].decode().splitlines():
                    if line[:1].isdigit():
                        w.writerow([now, copy, line.split(",", 1)[0]])
            f.flush()
            time.sleep(0.05)


def holds(ticklog, min_ticks, gap_ms=500):
    """[(slot, start_ms, end_ms)] in wall ms: runs of >= min_ticks Empty ticks for a slot, and
    relay pauses (no tick for gap_ms: nobody's input came in) as slot "-"."""
    base, playing, runs, open_, last = 0, False, [], {}, None
    for line in open(ticklog):
        e = json.loads(line)
        k = e.get("k")
        if k == "setup":
            base = e["unix_ms"]
        elif k == "play":
            playing = True
        elif k == "tick" and playing:
            t = base + e["t"]
            if last is not None and t - last >= gap_ms:
                runs.append(("-", last, t))
            last = t
            for x in e["e"]:
                s = x["s"]
                if x["k"] == 1:
                    open_.setdefault(s, [t, 0])[1] += 1
                elif s in open_:
                    start, n = open_.pop(s)
                    if n >= min_ticks:
                        runs.append((s, start, t))
    return sorted(runs, key=lambda r: r[1])


def rates(samples, start, end):
    """{copy: (frames/s, rows, longest flush gap ms)} from the flush just before start to the
    first flush after end. A copy that keeps up flushes every ~1000 ms (30 rows)."""
    out = {}
    for copy in sorted({c for _, c, _ in samples}):
        times = sorted({t for t, c, _ in samples if c == copy})
        before = [t for t in times if t <= start]
        after = [t for t in times if t > end]
        if not before or not after:
            continue
        t0, t1 = before[-1], after[0]
        n = sum(1 for t, c, _ in samples if c == copy and t0 < t <= t1)
        span = [t for t in times if t0 <= t <= t1]
        gap = max(b - a for a, b in zip(span, span[1:]))
        out[copy] = (FRAMES_PER_ROW * n * 1000 / (t1 - t0), n, gap)
    return out


def report(samples_path, ticklog, min_ticks):
    samples = [(int(r["wall_ms"]), int(r["copy"]), int(r["index"])) for r in csv.DictReader(open(samples_path))]
    for slot, start, end in holds(ticklog, min_ticks):
        r = rates(samples, start, end)
        cols = "  ".join(f"copy {c}: {fps:.1f} frames/s, {n} rows, longest gap {gap} ms"
                         for c, (fps, n, gap) in r.items())
        print(f"slot {slot} held {end - start} ms from {start}: {cols}")


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["tail"]:
        tail(a[1], float(a[2]), a[3:])
    elif a[:1] == ["report"]:
        report(a[1], a[2], int(a[a.index("--min-ticks") + 1]) if "--min-ticks" in a else 15)
    else:
        sys.exit(__doc__)
