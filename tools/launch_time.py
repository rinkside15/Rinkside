"""Launch milestones from a game log written by scripts/launch_time.ps1.

    python tools/launch_time.py <log> [--react REGEX] [--csv out.csv]

Seconds from the first log line (process start) to: the guest module launch,
the title taking START (the last "[dev-pad] mark press" before the frontend's
first reaction to it, --react) and the main menu (first [nhl-vk-fps] report
with 85+ draws per frame).
"""
import argparse
import datetime
import re
import sys

STAMP = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\]")
# The frontend's first file open after the title takes START.
DEFAULT_REACT = r"\[db-open\] db\\nhlng\.db"


def milestones(lines, react):
    t0 = launch = title = menu = reacted = None
    last_press = None
    react_re = re.compile(react)
    menu_re = re.compile(r"draws/frame=(\d+)")
    for line in lines:
        m = STAMP.match(line)
        if not m:
            continue
        t = datetime.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp()
        if t0 is None:
            t0 = t
        if launch is None and "Preparing module launch" in line:
            launch = t - t0
        if "[dev-pad] mark press" in line:
            last_press = t - t0
        if reacted is None and react_re.search(line):
            reacted = t - t0
            title = last_press
        if menu is None and "[nhl-vk-fps]" in line:
            d = menu_re.search(line)
            if d and int(d.group(1)) >= 85:
                menu = t - t0
    return {"launch": launch, "title": title, "react": reacted, "menu": menu}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--react", default=DEFAULT_REACT)
    ap.add_argument("--csv")
    a = ap.parse_args()
    with open(a.log, encoding="utf-8", errors="replace") as f:
        r = milestones(f, a.react)
    fmt = lambda v: "-" if v is None else f"{v:.1f}"
    after = None if r["title"] is None or r["menu"] is None else r["menu"] - r["title"]
    print(f"[launch] start->module {fmt(r['launch'])} s  start->title {fmt(r['title'])} s  "
          f"title->menu {fmt(after)} s  start->menu {fmt(r['menu'])} s")
    if a.csv:
        with open(a.csv, "a", encoding="utf-8") as f:
            f.write(f"{a.log},{fmt(r['launch'])},{fmt(r['title'])},{fmt(after)},{fmt(r['menu'])}\n")
    return 0 if r["menu"] is not None else 1


if __name__ == "__main__":
    sys.exit(main())
