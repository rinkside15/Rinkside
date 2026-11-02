#!/usr/bin/env python3
"""Lines up the sync traces of one Team Play match and shows where the copies parted.

Each player's game uploads its trace to the match server (src/online/desync_trace.cpp,
POST /api/desync -> reports/desync/<time>-<user>.bin). Give the traces of one match:

    python tools/desync_compare.py reports/desync/20261102-0358*.bin
    python tools/desync_compare.py --near "2026-11-02 03:58" reports/desync/   # group by start time

For each game time recorded by every trace, the copies are grouped by sync state; at the
first game time where they disagree, every object whose bytes differ is listed with the
differing 32-bit words (as big-endian u32 and float), majority value first, and the same for
the record before (still in step) so the change can be followed.
"""

from __future__ import annotations

import argparse
import datetime as dt
import pathlib
import struct
import sys
from collections import Counter, defaultdict

MAGIC = b"NHLDSY1\0"


class Trace:
    def __init__(self, path: pathlib.Path):
        self.path = path
        self.name = path.stem.split("-", 2)[-1]
        data = path.read_bytes()
        if not data.startswith(MAGIC):
            raise ValueError(f"{path}: not a sync trace")
        version, self.count, self.size, self.first_ms, records = struct.unpack_from("<IIIqI", data, 8)
        if version != 1:
            raise ValueError(f"{path}: version {version}")
        pos = 8 + struct.calcsize("<IIIqI")
        snap = bytearray(self.count * self.size)
        self.records: dict[int, dict] = {}
        for _ in range(records):
            time, state, tag, _, short = struct.unpack_from("<IIBBh", data, pos)
            pos += 12
            bodies = struct.unpack_from(f"<{self.count}I", data, pos)
            pos += 4 * self.count
            (enc,) = struct.unpack_from("<I", data, pos)
            pos += 4
            end, i = pos + enc, 0
            while pos < end:
                zeros, lits = struct.unpack_from("<HH", data, pos)
                pos += 4
                i += zeros
                for k in range(lits):
                    snap[i + k] ^= data[pos + k]
                i += lits
                pos += lits
            self.records[time] = {"state": state, "tag": tag, "short": short, "bodies": bodies, "bytes": bytes(snap)}

    def start(self) -> dt.datetime:
        return dt.datetime.fromtimestamp(self.first_ms / 1000, dt.timezone.utc)


def words(b: bytes, obj: int, size: int) -> list[int]:
    return list(struct.unpack_from(f">{size // 4}I", b, obj * size))


def as_float(u: int) -> float:
    return struct.unpack(">f", struct.pack(">I", u))[0]


def show_record(traces: list[Trace], time: int, majority: set[str]) -> None:
    t0 = traces[0]
    recs = {t.name: t.records[time] for t in traces}
    for obj in range(t0.count):
        per = {n: words(r["bytes"], obj, t0.size) for n, r in recs.items()}
        diffs = [w for w in range(t0.size // 4) if len({tuple([p[w]]) for p in per.values()}) > 1]
        if not diffs:
            continue
        label = "puck" if obj == 0 else f"object {obj - 1}"
        print(f"  {label} (body {recs[t0.name]['bodies'][obj]:08X}): {len(diffs)} word(s) differ")
        for w in diffs[:24]:
            vals = Counter(p[w] for p in per.values())
            cells = []
            for v, _ in vals.most_common():
                who = ",".join(n for n, p in per.items() if p[w] == v)
                cells.append(f"{v:08X} ({as_float(v):.9g}) [{who}]")
            print(f"    +{4 * w:3d}: " + "  |  ".join(cells))
    shorts = {n: r["short"] for n, r in recs.items()}
    if len(set(shorts.values())) > 1:
        print(f"  short: {shorts}")


def compare(traces: list[Trace]) -> None:
    for t in traces:
        times = sorted(t.records)
        print(f"{t.name}: {len(times)} records, game time {times[0]}..{times[-1]}, started {t.start():%Y-%m-%d %H:%M:%S} UTC")
    common = sorted(set.intersection(*(set(t.records) for t in traces)))
    if not common:
        print("no game time in common")
        return
    prev = None
    for time in common:
        groups = defaultdict(list)
        for t in traces:
            groups[t.records[time]["state"]].append(t.name)
        if len(groups) == 1:
            prev = time
            continue
        ranked = sorted(groups.items(), key=lambda g: -len(g[1]))
        print(f"\nFIRST DIFFERENCE at game time {time}: " +
              "  ".join(f"{s:08X} {names}" for s, names in ranked))
        if prev is not None:
            print(f"\nlast record in step (game time {prev}), bytes that already differ:")
            show_record(traces, prev, set(ranked[0][1]))
        print(f"\ngame time {time}:")
        show_record(traces, time, set(ranked[0][1]))
        later = [x for x in common if x > time]
        back = next((x for x in later if len({t.records[x]["state"] for t in traces}) == 1), None)
        print(f"\nback in step: {'at game time ' + str(back) if back is not None else 'never (within the traces)'}")
        return
    print(f"in step at all {len(common)} common records")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+", type=pathlib.Path)
    ap.add_argument("--near", help="UTC 'YYYY-MM-DD HH:MM': keep the traces of a match that started within 2 min")
    a = ap.parse_args()
    files = [f for p in a.paths for f in (sorted(p.glob("*.bin")) if p.is_dir() else [p])]
    traces = [Trace(f) for f in files]
    if a.near:
        at = dt.datetime.strptime(a.near, "%Y-%m-%d %H:%M").replace(tzinfo=dt.timezone.utc)
        traces = [t for t in traces if abs((t.start() - at).total_seconds()) <= 120]
    if len(traces) < 2:
        print("need two traces or more of the same match", file=sys.stderr)
        return 1
    compare(traces)
    return 0


if __name__ == "__main__":
    sys.exit(main())
