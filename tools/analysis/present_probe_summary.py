"""One-line summary for scripts/e2e/present_probe.ps1.

    python tools/analysis/present_probe_summary.py <presentmon.csv> <bench.log> <tag> <gpu %>

Reports, for the gameplay part of the log (after "[dev-pad] mark ingame"):
- the in-game counter ([nhl-present]: frames presented to the window per second
  and the slowest frame of each second),
- PresentMon's count of presents and the time between displayed frames,
- the game's own swap rate ([nhl-vk-fps], gameplay seconds only),
- average GPU load sampled during the capture.
"""
import csv
import re
import statistics
import sys


def main():
    path, log, tag, gpu = sys.argv[1], sys.argv[2], sys.argv[3], float(sys.argv[4])
    text = open(log, encoding="utf-8", errors="replace").read()
    start = text.find("[dev-pad] mark ingame")
    text = text[start:] if start >= 0 else text

    shown = [(float(m[1]), float(m[2]))
             for m in re.finditer(r"\[nhl-present\] fps=([\d.]+) max_ms=([\d.]+)", text)][-40:]
    focus = [int(m[1]) for m in re.finditer(r"\[nhl-present\] .*? focus=(\d)", text)][-40:]
    shown_txt = (f"in-game counter {statistics.mean(s[0] for s in shown):.1f} fps "
                 f"(slowest frame median {statistics.median(s[1] for s in shown):.1f} ms)"
                 if shown else "in-game counter n/a")

    swaps = [float(m[1]) for m in re.finditer(
        r"\[nhl-vk-fps\] fps=([\d.]+) .*?draws/frame=(\d+)", text) if int(m[2]) >= 1000][-20:]
    game_txt = f"game swaps {statistics.mean(swaps):.1f}/s" if swaps else "game swaps n/a"

    pm_txt = "PresentMon n/a"
    try:
        rows = list(csv.DictReader(open(path, encoding="utf-8-sig")))
        if len(rows) >= 2:
            span = (float(rows[-1]["TimeInMs"]) - float(rows[0]["TimeInMs"])) / 1000
            dc = sorted(float(r["MsBetweenDisplayChange"]) for r in rows
                        if r["MsBetweenDisplayChange"] not in ("NA", ""))
            modes = ", ".join(sorted({r["PresentMode"] for r in rows}))
            pm_txt = (f"PresentMon {len(rows) / span:.1f} fps, displayed-frame gap median "
                      f"{statistics.median(dc):.2f} ms p99 {dc[int(len(dc) * 0.99)]:.2f} ms ({modes})")
    except FileNotFoundError:
        pass

    focus_txt = f"focused {100.0 * sum(focus) / len(focus):.0f}% of seconds" if focus else "focus n/a"
    print(f"{tag}: {shown_txt} | {focus_txt} | {pm_txt} | {game_txt} | GPU {gpu:.0f}%")


if __name__ == "__main__":
    main()
