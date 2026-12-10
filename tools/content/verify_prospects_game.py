"""Checks a 32-team offline career save (Be a GM / Be a Pro) for its Top Prospects teams and the June Prospects
Game (documentation/game/bagm-32-teams.md, stage Z; report 2026-12-09: a 32-team Be a GM had neither team, the
fixture got stray NHL keys and the game crashed on the way to the ice).

    py tools/content/verify_prospects_game.py --save "<user>/<xuid>/454109EC/00000001/DYNASTY .../DYNASTY ..." \\
        --meta "<game>/_mods/db/nhlng-meta.xml" [--out report.txt] [--json out.json] [--expect-keys 124,125]

Exit code 0 when:
- the career has Top Prospects Red (exhibition team 214) and White (215), once each, on keys below 126;
- league states 57 / 58 (NHL tier) hold those keys;
- every team key is unique and below 126, and the keys before the two teams keep the 32-team layout (NHL 0-31 on
  their slots, AHL 32-61 on slots 32-61, Coachella Valley 62 = 234, Henderson 63 = 235);
- every Prospects Game fixture in the league's games (round 5) is between the two teams.
Exit code 1 otherwise, 2 when the save cannot be read.

Ways it could report wrongly (written before the code):
- the save is not a league save (no leagueteams): exit 2, never a pass on nothing;
- a 30-team career (no Seattle / Vegas): its layout differs; it fails the layout check, so the caller checks only
  32-team saves;
- a fixture of another kind with round 5: only rows between two keys that are not both NHL clubs pass, so a stray
  NHL pair (the bug) fails, and the report lists every round-5 row to look at;
- a save made before the fixture exists (a new career: the game adds it later): "no fixture yet" is reported, not
  failed, and the teams and states are still checked.
"""
import argparse
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import gmc_template as gt  # noqa: E402

RED, WHITE = 214, 215
LIMIT = 126  # keys 126 / 127 are the game's own ("no team" is 127)


def expected_slot(key):
    if 0 <= key <= 61:
        return key
    return {62: 234, 63: 235}.get(key)


def check(save, meta, expect_keys=None):
    S = gt.load_save(save, meta)
    teams = S.get("leagueteams") or []
    if not teams:
        print(f"{save}: no league teams (not a league save?)", file=sys.stderr)
        sys.exit(2)
    lines, fails = [], []
    keys = [t["index"] for t in teams]
    by_key = {t["index"]: t for t in teams}
    lines.append(f"teams: {len(teams)}, keys {min(keys)}-{max(keys)}")
    if len(set(keys)) != len(keys):
        fails.append("duplicate team keys")
    if max(keys) >= LIMIT:
        fails.append(f"a team key past {LIMIT - 1}: {sorted(k for k in keys if k >= LIMIT)}")
    for k in range(64):
        want = expected_slot(k)
        got = by_key.get(k, {}).get("teamid")
        if got != want:
            fails.append(f"key {k}: team {got}, expected {want} (32-team layout)")
    found = {}
    for tid, name in ((RED, "Red"), (WHITE, "White")):
        ks = [t["index"] for t in teams if t["teamid"] == tid]
        lines.append(f"Top Prospects {name} (team {tid}): keys {ks}")
        if len(ks) != 1:
            fails.append(f"Top Prospects {name}: {len(ks)} entries")
        else:
            found[tid] = ks[0]
    if expect_keys and [found.get(RED), found.get(WHITE)] != expect_keys:
        fails.append(f"keys {[found.get(RED), found.get(WHITE)]}, expected {expect_keys}")
    states = {s["type"]: s for s in S.get("leaguestates") or [] if s["type"] in (57, 58) and s["tier"] == 0}
    for typ, tid in ((57, RED), (58, WHITE)):
        s = states.get(typ)
        lines.append(f"state {typ}: {s}")
        if not s:
            fails.append(f"state {typ} missing")
        elif tid in found and s["value"] != found[tid]:
            fails.append(f"state {typ} = {s['value']}, team {tid} is on key {found[tid]}")
    games = [g for g in S.get("leaguescheduletable") or [] if g["round"] == 5]
    if not games:
        lines.append("Prospects Game fixture: none yet")
    pair = {found.get(RED), found.get(WHITE)}
    for g in games:
        lines.append(f"round-5 game: {g}")
        if {g["home"], g["away"]} != pair:
            fails.append(f"Prospects Game {g['month'] + 1}/{g['day']}: home {g['home']} away {g['away']}, "
                         f"expected the keys {sorted(k for k in pair if k is not None)}")
    return {"ok": not fails, "fails": fails, "lines": lines, "teams": len(teams), "keys": found,
            "fixtures": games}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--save", required=True)
    ap.add_argument("--meta", required=True)
    ap.add_argument("--out")
    ap.add_argument("--json")
    ap.add_argument("--expect-keys", help="e.g. 124,125")
    a = ap.parse_args()
    expect = [int(x) for x in a.expect_keys.split(",")] if a.expect_keys else None
    r = check(a.save, a.meta, expect)
    text = "\n".join(r["lines"] + [f"FAIL {f}" for f in r["fails"]] + ["PASS" if r["ok"] else "FAIL"])
    print(text)
    if a.out:
        pathlib.Path(a.out).write_text(text + "\n", encoding="utf-8")
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps(r, indent=1, default=str), encoding="utf-8")
    sys.exit(0 if r["ok"] else 1)


if __name__ == "__main__":
    main()
