"""Press -> screen usable times from a game log with the front end's script traces.

Run the game with NHL_APT_TRACE=1 and NHL_LOG_ASSET_OPENS=1 and mark each press in the
scripted pad (shared/diagnostics/dev_pad.cpp) as "mark open <name>" or "mark back <name>" right before
the button (scripts/e2e/menu_online_bench.ps1 does this). Then:
    python -B menu_press_times.py <game.log> [...]

Per press, in seconds from the guest's key-down (the first "onKeyDown()" trace after the mark):
  screen   open: the new screen's own file opened (fe\\ion\\...\\screens\\..., not modeentry)
  usable   open: the screen's fly-in finished and it takes input ("[ScreenTransitionManager]
           onAnimateInComplete"); back: the main menu is showing ("Flow menu change: true")
  pictures open: its first picture archive (artassets\\ranks, matchmakingcarouselicons)
"""
import collections
import datetime
import re
import statistics
import sys

LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\] \[\w+\] \[\w+\] \[t\d+\] (.*)")
MARK = re.compile(r"\[dev-pad\] mark (open|back) (\S+)")
# The target screen, not the blank screen (back) or the online entry screen on the way.
SCREEN = re.compile(r"\[asset-open\] fe\\ion\\(?!\S*\\(blank|modeentry)\.big)\S*\\screens\\\S+")
PICTURE = re.compile(r"\[asset-open\] \S*(artassets\\ranks\\|matchmakingcarouselicons\\)")


def presses(path):
    """[(kind, name, {metric: seconds})] for every marked press in one log."""
    lines = []
    for raw in open(path, encoding="utf-8", errors="replace"):
        m = LINE.match(raw)
        if m:
            t = datetime.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp()
            lines.append((t, m.group(2)))
    out = []
    for i, (_, text) in enumerate(lines):
        m = MARK.search(text)
        if not m:
            continue
        kind, name = m.groups()
        end = next((j for j in range(i + 1, len(lines)) if "[dev-pad] mark " in lines[j][1]), len(lines))
        rest = lines[i + 1:end]
        down = next((t for t, s in rest if "onKeyDown()" in s), None)
        if down is None:
            continue
        after = [(t - down, s) for t, s in rest if t >= down]

        def first(test):
            return next((round(dt, 3) for dt, s in after if test(s)), None)

        if kind == "open":
            got = {"screen": first(SCREEN.search),
                   "usable": first(lambda s: "[ScreenTransitionManager] onAnimateInComplete" in s),
                   "pictures": first(PICTURE.search)}
        else:
            got = {"usable": first(lambda s: "Flow menu change: true" in s)}
        out.append((kind, name, got))
    return out


def main():
    rows = collections.defaultdict(lambda: collections.defaultdict(list))
    for path in sys.argv[1:]:
        for kind, name, got in presses(path):
            for metric, v in got.items():
                if v is not None:
                    rows[f"{kind} {name}"][metric].append(v)
    print(f"{'press':24} {'metric':9} {'n':>2} {'median':>7} {'min':>6} {'max':>6}")
    for press, metrics in rows.items():
        for metric, vs in metrics.items():
            print(f"{press:24} {metric:9} {len(vs):2d} {statistics.median(vs):7.2f} {min(vs):6.2f} {max(vs):6.2f}")


if __name__ == "__main__":
    main()
