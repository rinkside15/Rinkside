"""Checks EASHL 3 on 3 penalties in game logs written with NHL_3V3_TRACE=1 (offline/gameplay/overtime.cpp).

Usage: py tools/analysis/penalty_check.py <log> [<log> ...]   (the copies of one match; the first is the reference)

Reads the "[3v3] ice:" lines (each team's strength, its skaters on the ice G LD RD LW C RW with "*" for
one in the box, and its box), the penalty lines and the SITCOM changes ([observer], 3 -> 4 is the puck
drop, 4 -> 5 a whistle). Every copy must pass:
  - a penalty takes exactly one skater off its team (none below 0), a penalty over gives one back;
  - at every puck drop each team has as many skaters on the ice as its strength, none of them boxed;
  - within 3 s of a penalty over, that team has its strength on the ice (the player is out of the box);
  - in live play no team is short of its strength for more than 3 s (2 on 1 where 2 on 2 is due);
  - at every faceoff (the "[faceoff-state] kind=team" lines, the players each team lines up, with their
    positions): as many skaters as the strength, none of them in the box, someone at C to take the draw,
    every skater within 16 m of the dot (a player left at another circle), and every human whose player is
    not boxed lined up while his team's strength has room for its humans (the humans: the players the
    "[lineup] first faceoff team <t>: ...(held to <roster index>)" lines name, team * 20 + index).
All copies must log the same penalties in the same order, with the same strengths.
Prints one PASS/FAIL line per check and exits 1 on any FAIL.
"""

import re
import sys
from datetime import datetime

LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\].*?\[(3v3|observer)\] (.*)$")
TEAM = re.compile(r"team (\d) \((\d+)\): ice((?: \S+){6}) box")
PENALTY = re.compile(r"penalty \(team (\d)\): (\d+) on (\d+)")
OVER = re.compile(r"penalty over \(team (\d)\): (\d+) on (\d+)")
SITCOM = re.compile(r"SITCOM (-?\d+) -> (-?\d+)")
FACEOFF = re.compile(r"\[faceoff-state\] kind=team R=(\d+) team=(\d) entries=(.*)$")
ENTRY = re.compile(r"(\d):obj=(\d+),x=(-?[\d.]+)/\w+,z=(-?[\d.]+)/")
HELD = re.compile(r"\[lineup\] first faceoff team (\d): (.*)$")
BOX = re.compile(r"team (\d) \((\d+)\): ice(?: \S+){6} box((?: \d+:\d+q?)*)")
GRACE = 3.0
NEAR = 16.0


def on_ice(cells):
    """Unboxed and boxed skaters among the 5 skater positions (the first cell is the goalie)."""
    skaters = [c for c in cells[1:] if c != "-"]
    return sum(not c.endswith("*") for c in skaters), sum(c.endswith("*") for c in skaters)


def check_faceoff(stamp, lineup, strengths, boxes, humans):
    """Fails for one faceoff: lineup = {team: {entry: (player, x, z)}}."""
    fails = []
    centers = [v[1:] for t in lineup.values() for e, v in t.items() if e == 4]
    if not centers:
        return [f"{stamp} faceoff: nobody at C on either team"]
    dot = (sum(c[0] for c in centers) / len(centers), sum(c[1] for c in centers) / len(centers))
    for team, entries in sorted(lineup.items()):
        skaters = {e: v for e, v in entries.items() if e != 0}
        players = {v[0] for v in skaters.values()}
        strength, boxed = strengths[team], boxes[team]
        if len(skaters) != strength:
            fails.append(f"{stamp} faceoff: team {team} lines up {len(skaters)} skaters {sorted(players)}, strength {strength}")
        if players & boxed:
            fails.append(f"{stamp} faceoff: team {team} lines up {sorted(players & boxed)} from the box")
        if strength > 0 and 4 not in skaters:
            fails.append(f"{stamp} faceoff: team {team} has nobody at C")
        for e, (player, x, z) in sorted(skaters.items()):
            far = ((x - dot[0]) ** 2 + (z - dot[1]) ** 2) ** 0.5
            if far > NEAR:
                fails.append(f"{stamp} faceoff: team {team} player {player} {far:.0f} m from the dot ({x:.0f},{z:.0f})")
        free = [h for h in humans if h // 20 == team and h not in boxed]
        if 0 < len(free) <= strength:
            for h in free:
                if h not in players:
                    fails.append(f"{stamp} faceoff: team {team} human player {h} not lined up ({sorted(players)})")
    return fails


def check(path):
    fails, events = [], []
    humans = set()
    strengths, boxes = [3, 3], [set(), set()]
    lineup, lineup_r, faceoffs = {}, None, 0
    counts = [3, 3]
    ice = None  # the latest (time, [(strength, free, boxed)] * 2)
    live = False
    short_since = [None, None]
    due = []  # (deadline, team, what) waiting for a team at full strength
    drops = 0
    for raw in open(path, encoding="utf-8", errors="replace"):
        h = HELD.search(raw)
        if h:
            humans |= {int(h.group(1)) * 20 + int(i) for i in re.findall(r"held to (\d+)", h.group(2))}
            continue
        f = FACEOFF.search(raw)
        if f:
            if f.group(1) != lineup_r:
                lineup, lineup_r = {}, f.group(1)
            lineup[int(f.group(2))] = {int(e): (int(o), float(x), float(z)) for e, o, x, z in ENTRY.findall(f.group(3))}
            if len(lineup) == 2:
                faceoffs += 1
                fails.extend(check_faceoff(raw[1:24], lineup, strengths, boxes, humans))
                lineup, lineup_r = {}, None
            continue
        m = LINE.match(raw)
        if not m:
            continue
        t = datetime.strptime(m.group(1)[:23], "%Y-%m-%d %H:%M:%S.%f").timestamp()
        kind, text = m.group(2), m.group(3)
        if kind == "observer":
            s = SITCOM.search(text)
            if not s:
                continue
            if s.group(2) == "4" and s.group(1) == "3":
                live, drops = True, drops + 1
                if ice:
                    for team, (strength, free, boxed) in enumerate(ice[1]):
                        if free != strength or boxed:
                            fails.append(f"{m.group(1)} puck drop: team {team} has {free} skaters on (+{boxed} boxed), strength {strength}")
            elif s.group(1) == "4":
                live = False
                short_since = [None, None]
            continue
        p = PENALTY.search(text)
        o = OVER.search(text)
        if p or o:
            team = int((p or o).group(1))
            now = [int((p or o).group(2)), int((p or o).group(3))]
            want = list(counts)
            want[team] = max(counts[team] - 1, 0) if p else min(counts[team] + 1, 3)
            if now != want:
                fails.append(f"{m.group(1)} {text}: expected {want[0]} on {want[1]}")
            counts = now
            events.append(("penalty" if p else "over", team, tuple(now)))
            if o:
                due.append((t + GRACE, team, m.group(1) + " " + text))
            continue
        if text.startswith("ice:"):
            teams = TEAM.findall(text)
            if len(teams) != 2:
                continue
            for team, strength, box in BOX.findall(text):
                strengths[int(team)] = int(strength)
                boxes[int(team)] = {int(team) * 20 + int(b.split(":")[0]) for b in box.split()}
            state = []
            for team, (_, strength, cells) in enumerate(teams):
                free, boxed = on_ice(cells.split())
                state.append((int(strength), free, boxed))
            ice = (t, state)
            for team, (strength, free, _) in enumerate(state):
                if live and free < strength:
                    short_since[team] = short_since[team] or (t, m.group(1), text)
                else:
                    short_since[team] = None
            for item in list(due):
                deadline, team, what = item
                strength, free, _ = state[team]
                if free >= strength:
                    due.remove(item)
        for team in range(2):
            if short_since[team] and live and t - short_since[team][0] > GRACE:
                fails.append(f"{short_since[team][1]} team {team} short in live play for over {GRACE} s: {short_since[team][2]}")
                short_since[team] = None
        for item in list(due):
            if t > item[0]:
                fails.append(f"{item[2]}: team {item[1]} not back to its strength within {GRACE} s")
                due.remove(item)
    return fails, events, drops, faceoffs


def main(paths):
    ok = True
    reference = None
    for path in paths:
        fails, events, drops, faceoffs = check(path)
        penalties = sum(e[0] == "penalty" for e in events)
        overs = sum(e[0] == "over" for e in events)
        strengths = sorted({e[2] for e in events})
        print(f"{'PASS' if not fails else 'FAIL'} {path}: {penalties} penalties, {overs} over, {drops} puck drops, {faceoffs} faceoffs, strengths {' '.join(f'{a}v{b}' for a, b in strengths)}")
        for f in fails:
            print(f"  {f}")
        ok &= not fails and penalties > 0 and faceoffs > 0
        if reference is None:
            reference = events
        elif events != reference:
            ok = False
            print(f"FAIL {path}: penalties differ from {paths[0]}")
    print("result:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
