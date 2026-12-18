#!/usr/bin/env python3
"""Lines up two copies' probe digests of one match and shows where they part.

Each copy run with NHL_PROBE=1 writes probe_digest_<pid>.csv (online/client/diagnostics/probe_digest.cpp):
one row per A tick, keyed by stream index (and sub, for two ticks under one record), with
a full hash and five group hashes (newer probes add the state group's parts after them).
Rows are matched on (index, sub):

    python tools/analysis/digest_compare.py p1/probe_digest_123.csv p2/probe_digest_456.csv

Reports the first tick whose full hash differs, which columns differ there and where each
first differs, how far that is after kickoff (one stream index = one 30 Hz A tick), and
every switch between differing and matching (re-convergence, e.g. after a faceoff).
Kickoff is the first common tick where the home skaters' hash changes on copy A (they stand
still through the intro); --kickoff <index> overrides it.
"""

from __future__ import annotations

import argparse
import sys

GROUPS = ("puck", "home", "away", "goalies", "state")
TICK_HZ = 30


class Rows(dict):
    """{(index, sub): [all, puck, ..., state, extra columns...]}; columns names [1:]."""
    columns = list(GROUPS)


def load(path, index_offset=0):
    rows = Rows()
    width = 0
    with open(path) as f:
        for line in f:
            if line.startswith("index"):
                # a_us and live (last) time the tick; they are not state.
                width = len(line.strip().split(","))
                rows.columns = [c for c in line.strip().split(",")[4:] if c not in ("a_us", "live")]
            elif line.strip() and not line.startswith("#"):
                p = line.strip().split(",")
                if len(p) < width:  # a copy stopped mid-write: its last row is cut short
                    continue
                # The last row for a key wins: a live-joined spectator's rows before its
                # restore reuse indices its later rows have.
                rows[(int(p[0]) + index_offset, int(p[1]))] = p[3:]
    return rows


def runs(keys, a, b, col):
    """[(first key, last key, same)] over the common keys for one column (0 = full hash)."""
    out = []
    for k in keys:
        same = a[k][col] == b[k][col]
        if out and out[-1][2] == same:
            out[-1][1] = k
        else:
            out.append([k, k, same])
    return out


def live_game_time(rows):
    """Compare confirmed live state at native game time, independent of local queue pops."""
    out = Rows()
    out.columns = rows.columns
    if "ad_a8" not in rows.columns:
        raise ValueError("live game-time alignment needs the ad_a8 and live probe columns")
    tick = rows.columns.index("ad_a8") + 1  # values start with the full hash
    for values in rows.values():
        if values[-1] == "1":
            out[(int(values[tick], 16), 0)] = values
    return out


def compare(a, b, kickoff=None):
    keys = sorted(a.keys() & b.keys())
    res = {"common": len(keys), "only_a": len(a.keys() - b.keys()), "only_b": len(b.keys() - a.keys())}
    if not keys:
        return res
    res["range"] = (keys[0][0], keys[-1][0])
    if kickoff is None:
        home = GROUPS.index("home") + 1
        kickoff = next((k[0] for prev, k in zip(keys, keys[1:]) if a[k][home] != a[prev][home]), None)
    res["kickoff"] = kickoff
    # Every tick, not only the printed runs (40 at most): the rigs' "identical from kickoff" verdict.
    res["differ_from_kickoff"] = (None if kickoff is None else
                                  sum(1 for k in keys if k[0] >= kickoff and a[k][0] != b[k][0]))
    res["runs"] = runs(keys, a, b, 0)
    first = next((k for k in keys if a[k][0] != b[k][0]), None)
    res["first"] = first
    cols = [c for c in getattr(a, "columns", GROUPS) if c in getattr(b, "columns", GROUPS)]
    res["columns"] = cols
    res["groups_at_first"] = [g for i, g in enumerate(cols, 1) if first and a[first][i] != b[first][i]]
    res["group_first"] = {}
    res["group_differ"] = {}
    for i, g in enumerate(cols, 1):
        diff = [k for k in keys if a[k][i] != b[k][i]]
        res["group_first"][g] = diff[0] if diff else None
        res["group_differ"][g] = len(diff)
    return res


def after(index, kickoff):
    if kickoff is None:
        return ""
    d = index - kickoff
    return f" ({d:+d} ticks, {d / TICK_HZ:+.1f} s from kickoff)"


def report(res, out=sys.stdout):
    w = lambda s="": print(s, file=out)
    w(f"common ticks: {res['common']} (only in A: {res['only_a']}, only in B: {res['only_b']})")
    if not res["common"]:
        return
    w(f"index range: {res['range'][0]}..{res['range'][1]}; kickoff: {res['kickoff']}")
    if res["kickoff"] is not None:
        w(f"differing ticks from kickoff: {res['differ_from_kickoff']}")
    first = res["first"]
    if first is None:
        w("full hash: identical on every common tick")
    else:
        w(f"first differing tick: index {first[0]} sub {first[1]}{after(first[0], res['kickoff'])}")
        w(f"columns differing there: {', '.join(res['groups_at_first'])}")
    for g in res["columns"]:
        k = res["group_first"][g]
        if k is None:
            w(f"  {g:8} identical")
        else:
            w(f"  {g:8} first differs at {k[0]}{after(k[0], res['kickoff'])}; "
              f"differs on {res['group_differ'][g]}/{res['common']} ticks")
    w("full-hash runs (index range: same/differ):")
    rs = res["runs"]
    for r in rs[:40]:
        w(f"  {r[0][0]}..{r[1][0]}: {'same' if r[2] else 'DIFFER'}")
    if len(rs) > 40:
        w(f"  ... {len(rs) - 40} more runs")
    if first is not None:
        back = [r for r in rs if r[2] and r[0] > first]
        w(f"re-converged: {'yes, ' + str(len(back)) + ' time(s), first at index ' + str(back[0][0][0]) if back else 'no'}")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--kickoff", type=int, help="stream index of the opening faceoff")
    ap.add_argument("--index-offset-b", type=int, default=0,
                    help="align B's local queue counter using matching faceoff ordinal and sequence")
    ap.add_argument("--live-game-time", action="store_true",
                    help="compare live rows by native AD+0xA8 game time, independent of queue counters")
    args = ap.parse_args(argv)
    if args.index_offset_b:
        print(f"B index offset: {args.index_offset_b} (local queue counters aligned at faceoff)")
    a, b = load(args.a), load(args.b, args.index_offset_b)
    if args.live_game_time:
        print("alignment: native game time (live rows only)")
        a, b = live_game_time(a), live_game_time(b)
    report(compare(a, b, args.kickoff))


if __name__ == "__main__":
    main()
