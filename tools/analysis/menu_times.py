"""Menu load times from the game's own logs.

Run the game with NHL_LOG_ASSET_OPENS=1 (every file the game opens is logged with its time), play
normally, then:
    python -B menu_times.py [log or folder ...] [--gap 1.0] [--last N] [--csv out.csv]
Default input: the newest log in "D:\\NHL Legacy\\logs".

A load is a burst of file opens: it ends when no file opens for --gap seconds. Its time runs from
the first open to the last, so it leaves out the moment between the button press and the first
open. Each load is named after the screen file it opened (fe\\ion\\...\\screens\\<name>), else its
most common folder. Hitches are [nhl-vk-hitch] frames (50 ms or longer) during the load.
"""
import argparse
import collections
import csv
import datetime
import pathlib
import re
import statistics

LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\] \[\w+\] \[\w+\] \[t\d+\] (.*)")
OPEN = re.compile(r"\[asset-open\] (.+) \((\d+) bytes\)$")
HITCH = re.compile(r"\[nhl-vk-hitch\] frame_ms=([0-9.]+)")


def events(path):
    """(time, kind, path or ms, bytes) for each file open and hitch in one log."""
    for line in open(path, encoding="utf-8", errors="replace"):
        m = LINE.match(line)
        if not m:
            continue
        t = datetime.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp()
        if o := OPEN.search(m.group(2)):
            yield t, "open", o.group(1), int(o.group(2))
        elif h := HITCH.search(m.group(2)):
            yield t, "hitch", float(h.group(1)), 0


def label(paths):
    """The screens a load opened, in order (fe\\ion\\...\\screens\\<name>); else its menu or
    background file (the main menu opens menus\\mainmenuitems); else its most common folder."""
    parts = [p.replace("/", "\\").lower() for p in paths]
    for kind in ("\\screens\\", "\\menus\\", "\\background\\"):
        names = list(dict.fromkeys(p.split(kind, 1)[1].rsplit(".", 1)[0] for p in parts if kind in p))
        if names:
            return " > ".join(names[:3]) + (f" (+{len(names) - 3})" if len(names) > 3 else "")
    folders = collections.Counter("\\".join(p.split("\\")[:-1][-2:]) for p in parts)
    return folders.most_common(1)[0][0] or parts[0]


def loads(path, gap):
    """Bursts of file opens in one log, each with its hitches."""
    out, cur, hitches = [], None, []
    for t, kind, what, size in events(path):
        if kind == "hitch":
            hitches.append((t, what))
            continue
        if cur and t - cur["end"] > gap:
            out.append(cur)
            cur = None
        if not cur:
            cur = {"log": path.name, "start": t, "end": t, "files": [], "bytes": 0}
        cur["end"] = t
        cur["files"].append(what)
        cur["bytes"] += size
    if cur:
        out.append(cur)
    for c in out:
        h = [ms for t, ms in hitches if c["start"] <= t <= c["end"] + 0.25]
        c.update(label=label(c["files"]), secs=c["end"] - c["start"], n=len(c["files"]),
                 hitches=len(h), worst_ms=max(h, default=0.0),
                 menu=sum("\\fe\\" in f.lower().replace("/", "\\") or f.lower().startswith("fe")
                          for f in c["files"]) * 2 >= len(c["files"]))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("inputs", nargs="*", help="logs or folders (default: the newest game log)")
    ap.add_argument("--gap", type=float, default=1.0, help="seconds without a file open that end a load")
    ap.add_argument("--last", type=int, default=1, help="with a folder: this many newest logs")
    ap.add_argument("--all", action="store_true", help="also list loads that aren't menu files (matches, arenas)")
    ap.add_argument("--csv", help="also write every load to this CSV")
    a = ap.parse_args()
    files = []
    for i in a.inputs or [r"D:\NHL Legacy\logs"]:
        p = pathlib.Path(i)
        files += sorted(p.glob("nhllegacy_*.log"), key=lambda f: f.stat().st_mtime)[-a.last:] if p.is_dir() else [p]
    rows = [r for f in files for r in loads(f, a.gap) if a.all or r["menu"]]
    if not rows:
        print("No file opens found. Was the game started with NHL_LOG_ASSET_OPENS=1?")
        return
    print(f"{'time':8}  {'secs':>5}  {'files':>5}  {'hitches':>7}  {'worst ms':>8}  screen")
    for r in rows:
        when = datetime.datetime.fromtimestamp(r["start"]).strftime("%H:%M:%S")
        print(f"{when:8}  {r['secs']:5.2f}  {r['n']:5d}  {r['hitches']:7d}  {r['worst_ms']:8.0f}  {r['label']}")
    print(f"\nPer screen ({len(rows)} loads in {len(files)} log(s)):")
    by = collections.defaultdict(list)
    for r in rows:
        by[r["label"]].append(r)
    print(f"{'loads':>5}  {'median s':>8}  {'max s':>6}  {'files':>5}  screen")
    for name, rs in sorted(by.items(), key=lambda kv: -statistics.median(r["secs"] for r in kv[1])):
        print(f"{len(rs):5d}  {statistics.median(r['secs'] for r in rs):8.2f}  {max(r['secs'] for r in rs):6.2f}"
              f"  {round(statistics.median(r['n'] for r in rs)):5d}  {name}")
    if a.csv:
        with open(a.csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["log", "start", "seconds", "files", "bytes", "hitches", "worst_ms", "screen", "first_file", "last_file"])
            for r in rows:
                w.writerow([r["log"], datetime.datetime.fromtimestamp(r["start"]).isoformat(timespec="milliseconds"),
                            f"{r['secs']:.3f}", r["n"], r["bytes"], r["hitches"], f"{r['worst_ms']:.0f}", r["label"],
                            r["files"][0], r["files"][-1]])
        print(f"\nWrote {a.csv}")


if __name__ == "__main__":
    main()
