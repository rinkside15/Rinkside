"""Summarize menu probe runs (scripts/e2e/menu_bench.ps1, shared/diagnostics/menu_probe.cpp).

    python tools/analysis/menu_bench.py <run dir> [<run dir> ...]
    python tools/analysis/menu_bench.py --timeline <run dir>   per-second rates, for a hand-driven run

Each run dir holds probe.txt. Steps start at "mark step <kind> <name>" lines; a step's first
scripted press is its press. Per step:
  poll      press -> the guest's pad poll first returns the button
  ion       press -> the end of the first ION script step after that poll (the 30 Hz
            script runtime, where menu logic reads input)
  react     press -> the first presented frame, after the poll, in which more draws changed
            than in any frame of the 500 ms before the press (a heuristic: the highlight or
            screen visibly changing; "-" if none within 1 s)
  files     frontend files (fe\\...) opened in the step; loads = press -> the last one closed;
            gaps = summed time between one file's close and the next one's open
Frame pacing over idle steps and over open/back steps: intervals between presented frames
(p50/p90/p99/max), the share of intervals over 1.5x the median (uneven), and how many
presents showed a frame in which no draw changed (repeats of the same image).
"""
import collections
import statistics
import sys
from pathlib import Path


def load(run):
    ev = []
    for line in open(Path(run) / "probe.txt", encoding="utf-8", errors="replace"):
        parts = line.rstrip("\n").split(" ", 3)
        if len(parts) >= 3 and parts[0].isdigit():
            ev.append((int(parts[0]), parts[2], parts[3] if len(parts) > 3 else ""))
    return ev


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(p * len(v)))] if v else float("nan")


def steps(ev):
    marks = [(i, e) for i, e in enumerate(ev) if e[1] == "mark"]
    out = []
    for k, (i, e) in enumerate(marks):
        words = e[2].split()
        if len(words) < 3 or words[0] != "step":
            continue
        end = marks[k + 1][0] if k + 1 < len(marks) else len(ev)
        out.append((words[1], words[2], ev[i:end]))
    return out


def frames(seg):
    """(present time, changed draws of the swap it shows) for each present in seg."""
    changed = {}
    shown = []
    for t, kind, a in seg:
        if kind == "swap":
            f = a.split()
            changed[f[0]] = int(f[2])
        elif kind == "present":
            n = a.split()[0]
            shown.append((t, changed.get(n)))
    return shown


def measure_step(kind, seg, before):
    r = {}
    press = next(((t, int(a, 16)) for t, k, a in seg if k == "press"), None)
    if not press:
        return r
    t0, bit = press
    poll = next((t for t, k, a in seg if k == "poll" and t >= t0 and int(a, 16) & bit), None)
    if poll is None:
        return r
    r["poll"] = (poll - t0) / 1e3
    ion = next((t for t, k, a in seg if k == "ion" and t >= poll), None)
    if ion:
        r["ion"] = (ion - t0) / 1e3
    base = [c for t, c in frames(before) if c is not None and t >= t0 - 500_000]
    limit = max(base) if base else 0
    react = next((t for t, c in frames(seg) if t >= poll and c is not None and c > limit and t - t0 < 1_000_000),
                 None)
    if react:
        r["react"] = (react - t0) / 1e3
    if kind in ("open", "back"):
        opens = [(t, a.split(" ", 1)[1]) for t, k, a in seg if k == "open" and t >= t0 and " fe\\" in " " + a.split(" ", 1)[-1]]
        closes = [(t, a) for t, k, a in seg if k == "close" and t >= t0 and a.startswith("fe\\")]
        r["files"] = len(opens)
        if closes:
            r["loads"] = (closes[-1][0] - t0) / 1e3
        # Gaps: from each close to the next open.
        gaps, last_close = 0.0, None
        events = sorted([(t, "o") for t, _ in opens] + [(t, "c") for t, _ in closes])
        for t, k in events:
            if k == "o" and last_close is not None:
                gaps += (t - last_close) / 1e3
                last_close = None
            elif k == "c":
                last_close = t
        r["gaps"] = gaps
    return r


def pacing(segs):
    iv, repeats, shown = [], 0, 0
    for seg in segs:
        fr = frames(seg)
        for (t1, _), (t2, c) in zip(fr, fr[1:]):
            iv.append((t2 - t1) / 1e3)
        for _, c in fr:
            shown += 1
            repeats += c == 0
    if not iv:
        return None
    med = statistics.median(iv)
    return dict(n=len(iv), p50=med, p90=pct(iv, .9), p99=pct(iv, .99), max=max(iv),
                uneven=sum(x > 1.5 * med for x in iv) / len(iv), repeats=repeats / max(1, shown),
                fps=len(iv) / (sum(iv) / 1e3))


def rate(ev, kind):
    ts = [t for t, k, _ in ev if k == kind]
    return (len(ts) - 1) / ((ts[-1] - ts[0]) / 1e6) if len(ts) > 1 else 0


def fmt(v, w=6):
    return f"{v:{w}.0f}" if isinstance(v, (int, float)) and v == v else f"{'-':>{w}}"


def summary(runs):
    per = collections.defaultdict(list)  # (kind, name) -> list of result dicts
    idle, trans = [], []
    rates = collections.defaultdict(list)
    for run in runs:
        ev = load(run)
        for k in ("swap", "present", "tick", "ion"):
            rates[k].append(rate(ev, k))
        prev = []
        for kind, name, seg in steps(ev):
            per[(kind, name)].append(measure_step(kind, seg, prev))
            (idle if kind == "idle" else trans if kind in ("open", "back") else []).append(seg)
            prev = seg
    print(f"runs: {len(runs)}  " + "  ".join(f"{k}/s {statistics.mean(v):.1f}" for k, v in rates.items()))
    print("\nstep (median over repeats and runs; ms from the press)")
    print(f"{'step':28} {'n':>3} {'poll':>6} {'ion':>6} {'react':>6} {'loads':>6} {'files':>6} {'gaps':>6}")
    for (kind, name), rs in per.items():
        if kind == "idle":
            continue
        row = [f"{kind} {name}"[:28].ljust(28), f"{len(rs):3d}"]
        for key in ("poll", "ion", "react", "loads", "files", "gaps"):
            v = [r[key] for r in rs if key in r]
            row.append(fmt(statistics.median(v)) if v else fmt(None))
        print(" ".join(row))
    for label, segs in (("idle", idle), ("open/back", trans)):
        p = pacing(segs)
        if p:
            print(f"\npacing {label}: {p['fps']:.1f} presents/s, interval ms p50 {p['p50']:.2f} p90 {p['p90']:.2f} "
                  f"p99 {p['p99']:.2f} max {p['max']:.1f}; uneven {100 * p['uneven']:.1f}%; "
                  f"unchanged frames {100 * p['repeats']:.1f}%")


def timeline(run):
    ev = load(run)
    t0 = ev[0][0]
    by = collections.defaultdict(collections.Counter)
    files = collections.defaultdict(list)
    ivs = collections.defaultdict(list)
    last = None
    for t, k, a in ev:
        s = (t - t0) // 1_000_000
        by[s][k] += 1
        if k == "open" and " fe\\" in " " + a.split(" ", 1)[-1]:
            files[s].append(a.split(" ", 1)[1].split("\\")[-1])
        if k == "present":
            if last:
                ivs[s].append((t - last) / 1e3)
            last = t
    print("sec presents ion polls  max_ms  >15ms  files")
    for s in sorted(by):
        c = by[s]
        iv = ivs[s]
        print(f"{s:4d} {c['present']:8d} {c['ion']:3d} {c['poll']:5d} {max(iv) if iv else 0:7.1f} "
              f"{sum(x > 15 for x in iv):5d}  {' '.join(files[s])[:120]}")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "--timeline":
        timeline(sys.argv[2])
    else:
        summary(sys.argv[1:])
