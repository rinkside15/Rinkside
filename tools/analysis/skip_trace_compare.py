"""Compare copies' [skip-trace] lines (NHL_PROBE_SKIP_TRACE=1, online/client/diagnostics/c1_capture.cpp).

    py tools/analysis/skip_trace_compare.py p1.log p2.log p3.log [--rows 40]

Each copy logs one line per sim frame from its first SYNCHING (SITCOM 2). The copies'
local stream indices differ, so frames are aligned at FACEOFF enter (the first frame with
SITCOM 3, X). The script prints per-copy phase lengths (frames in SYNCHING, X to the first
non-zero game time, X to kickoff), how many frames the skip check skipped in each phase,
and the first frame offset from X where the skip result, counter, game time or staged
masks differ between copies, with the rows around it.
"""

import argparse
import re
import sys

LINE = re.compile(
    r"\[skip-trace\] f=(\d+) idx=(\d+) gt=(\d+) sitcom=(\d+) skip=(\d+) counter=(\d+) seq=(-?\d+) "
    r"valid=([0-9A-F]+) m200=([0-9A-F]+) m10=([0-9A-F]+)"
)
KEYS = ("f", "idx", "gt", "sitcom", "skip", "counter", "seq", "valid", "m200", "m10")
USED = re.compile(r"used=(-?\d+) pops=(\d+)")
NEXTA = re.compile(r"next_a=(\d) sub=(-?\d+)")


def load(path):
    rows = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = LINE.search(line)
            if m:
                v = m.groups()
                r = {k: (int(x, 16) if k in ("valid", "m200", "m10") else int(x)) for k, x in zip(KEYS, v)}
                u = USED.search(line)
                r["used"], r["pops"] = (int(u.group(1)), int(u.group(2))) if u else (None, None)
                na = NEXTA.search(line)
                r["next_a"], r["sub"] = (int(na.group(1)), int(na.group(2))) if na else (None, None)
                rows.append(r)
    return rows


def by_used(rows, x):
    """From X on: per consumed record (byte 2, unwrapped past 255), the frames that ran
    with it as the last popped record: [(counter, skip, gt), ...]."""
    out, order, wraps, prev = {}, [], 0, None
    for r in rows[x:]:
        u = r["used"]
        if u is None or u < 0:
            continue
        if prev is not None and u < prev - 128:
            wraps += 1
        prev = u
        key = wraps * 256 + u
        if key not in out:
            out[key] = []
            order.append(key)
        out[key].append((r["counter"], r["skip"], r["gt"], r["next_a"], r["sitcom"]))
    return out, order


def used_report(copies, xs, rows_out, window=12):
    maps = [by_used(rows, x) for (_, rows), x in zip(copies, xs)]
    if not all(o for _, o in maps):
        print("no used= fields (older log): skipping the per-record view")
        return
    # Align on the latest-starting copy's first record after X (the same record on every copy).
    firsts = [o[0] % 256 for _, o in maps]
    target = None
    for t in firsts:
        if all(any(k % 256 == t for k in o[:window]) for _, o in maps):
            target = t
            break
    if target is None:
        print(f"no common first record after X ({firsts})")
        return
    maps = [(m, o[next(i for i, k in enumerate(o) if k % 256 == target):]) for m, o in maps]
    print(f"per consumed record from X, aligned at record {target} (firsts {firsts})")
    n = min(len(o) for _, o in maps)
    diff = None
    for i in range(n):
        vals = [m[o[i]] for m, o in maps]
        if len({tuple(v) for v in vals}) > 1:
            diff = i
            break
    print(f"first record whose (counter, skip, gt, next_a, sitcom) frames differ: "
          f"{'none in ' + str(n) if diff is None else '#' + str(diff)}")
    lo = 0 if diff is None else max(0, diff - 3)
    for i in range(lo, min(n, lo + rows_out)):
        parts = [f"{o[i] % 256:3}: " + " ".join(f"c{c}{'s' if s else ' '}{'A' if a else 'B'}{st}g{g}" for c, s, g, a, st in m[o[i]])
                 for m, o in maps]
        mark = " *" if len({tuple(m[o[i]]) for m, o in maps}) > 1 else ""
        print(f"#{i:<4} " + " | ".join(f"{p:34}" for p in parts) + mark)


def first(rows, pred, start=0):
    for i in range(start, len(rows)):
        if pred(rows[i]):
            return i
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--rows", type=int, default=30)
    ap.add_argument("--kickoff", type=int, default=175)
    ap.add_argument("--from-start", action="store_true",
                    help="per-record view from each trace's first line instead of X")
    a = ap.parse_args()
    copies = [(p, load(p)) for p in a.logs]
    xs = []
    for path, rows in copies:
        if not rows:
            print(f"{path}: no [skip-trace] lines")
            return 1
        x = first(rows, lambda r: r["sitcom"] == 3)
        xs.append(x)
        if x is None:
            print(f"{path}: {len(rows)} frames, never reached FACEOFF (SITCOM 3)")
            continue
        k = first(rows, lambda r: r["gt"] >= a.kickoff, x)
        g1 = first(rows, lambda r: r["gt"] > 0, x)
        sync_skips = sum(r["skip"] for r in rows[:x])
        post = rows[x:k] if k is not None else rows[x:]
        print(f"{path}: SYNCHING {x} frames ({sync_skips} skipped), counter at X {rows[x]['counter']}, "
              f"X idx {rows[x]['idx']} seq {rows[x]['seq']}; first gt>0 at X+{None if g1 is None else g1 - x}; "
              f"kickoff (gt>={a.kickoff}) at X+{None if k is None else k - x}; X..kickoff skipped "
              f"{sum(r['skip'] for r in post)} of {len(post)}")
    if any(x is None for x in xs):
        return 1
    n = min(len(rows) - x for (_, rows), x in zip(copies, xs))
    cols = ("skip", "counter", "gt", "valid", "m200", "m10", "sitcom")
    diff_at = None
    for off in range(n):
        vals = [tuple(rows[x + off][c] for c in cols) for (_, rows), x in zip(copies, xs)]
        if len(set(vals)) > 1:
            diff_at = off
            break
    # Before X too: align backwards from X.
    back = min(xs)
    diff_before = None
    for off in range(1, back + 1):
        vals = [tuple(rows[x - off][c] for c in cols) for (_, rows), x in zip(copies, xs)]
        if len(set(vals)) > 1:
            diff_before = -off
            break
    print(f"aligned at X: first difference after X at X+{diff_at}; nearest difference before X at "
          f"{'X' + str(diff_before) if diff_before else 'none'} (checked {back} frames)")
    center = diff_at if diff_at is not None else 0
    lo, hi = max(-back, center - 5), min(n, center + a.rows)
    hdr = "off   " + " | ".join(f"c{i + 1} skip cnt gt   val m200 m10 st seq" for i in range(len(copies)))
    print(hdr)
    for off in range(lo, hi):
        parts = []
        for (_, rows), x in zip(copies, xs):
            r = rows[x + off]
            parts.append(f"   {r['skip']}    {r['counter']}  {r['gt']:4} {r['valid']:03X} {r['m200']:03X}  "
                         f"{r['m10']:03X} {r['sitcom']:2} {r['seq']:3}")
        mark = " *" if len({p.split()[0:6].__str__() for p in parts}) > 1 else ""
        print(f"{off:+5} " + " |".join(parts) + mark)
    print()
    if a.from_start:
        used_report(copies, [0] * len(copies), a.rows, window=400)
    else:
        used_report(copies, xs, a.rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
