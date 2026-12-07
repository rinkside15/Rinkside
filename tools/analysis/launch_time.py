"""Launch milestones from a game log written by scripts/e2e/launch_time.ps1.

    python tools/analysis/launch_time.py <log> [--csv out.csv]

Seconds from the first log line (process start) to: the guest module launch, the
language picker, the press-start title screen and the main menu (first
[nhl-vk-fps] report with 85+ draws per frame). "picker wait" is how long the
picker stood before the legal screen replaced it: the script's A press, not the
game. Screens come from NHL_LOG_ASSET_OPENS lines.
"""
import argparse
import datetime
import re
import sys

STAMP = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\]")
MARKS = {
    "launch": "Preparing module launch",
    "picker": r"bootflow\languageselect.big",
    "legal": r"bootflow\01_legal.big",
    "title": r"bootflow\03_pressstart.big",
}


def milestones(lines):
    t0 = None
    r = dict.fromkeys(list(MARKS) + ["menu"])
    menu_re = re.compile(r"draws/frame=(\d+)")
    for line in lines:
        m = STAMP.match(line)
        if not m:
            continue
        t = datetime.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp()
        if t0 is None:
            t0 = t
        for k, text in MARKS.items():
            if r[k] is None and text in line:
                r[k] = t - t0
        if r["menu"] is None and "[nhl-vk-fps]" in line:
            d = menu_re.search(line)
            if d and int(d.group(1)) >= 85:
                r["menu"] = t - t0
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--csv")
    a = ap.parse_args()
    with open(a.log, encoding="utf-8", errors="replace") as f:
        r = milestones(f)
    fmt = lambda v: "-" if v is None else f"{v:.1f}"
    wait = None if r["picker"] is None or r["legal"] is None else r["legal"] - r["picker"]
    print(f"[launch] start->module {fmt(r['launch'])} s  start->picker {fmt(r['picker'])} s  "
          f"picker wait {fmt(wait)} s  start->title {fmt(r['title'])} s  start->menu {fmt(r['menu'])} s")
    if a.csv:
        with open(a.csv, "a", encoding="utf-8") as f:
            f.write(f"{a.log},{fmt(r['launch'])},{fmt(r['picker'])},{fmt(wait)},{fmt(r['title'])},"
                    f"{fmt(r['menu'])}\n")
    return 0 if r["menu"] is not None else 1


if __name__ == "__main__":
    sys.exit(main())
