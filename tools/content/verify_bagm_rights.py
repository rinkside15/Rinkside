"""Checks a new offline league (Be a GM / Season / Be a Pro save) against the roster it was made from: every
player with an NHL team's rights in the roster (exhibitionplayerbiotable.proteam 0-31) should be in the league
with the same rights and contract status, wherever he plays (his NHL team, an AHL club, a club outside the NHL
and AHL, or no club at all: an unsigned prospect). Player reports 2026-11-27: a new league took the rights and
contracts of every player on an AHL club and left prospects with no club out.

    py tools/content/verify_bagm_rights.py --save "<user>/<xuid>/454109EC/00000001/DYNASTY .../DYNASTY ..." \\
        --db "<game>/_mods/db/nhlng.db" --meta "<game>/_mods/db/nhlng-meta.xml" [--out report.txt] [--json out.json]

Exit code 0 when no AHL club's player lost his NHL rights or contract on his club and at most 2% of the players
with rights and no club (prospects, at least 2) are missing or lost their rights, 1 otherwise. The 2% are roster
players the game cannot load (no roster link). Players the league released past a farm club's 40 fail above 2% of
the AHL's players. Other clubs' players left out or released are reported, not checked (the game's own rules,
documentation/game/bagm-32-teams.md).

Ways it could report wrongly (written before the code):
- the save is not a league save (no leagueplayerbiotable): stop with an error, never a pass on nothing;
- roster and league players matched by name: two players share names (three Carbonneaus) -> match on the roster's
  player id (exhibitionplayerbiotable.game_id = leagueplayerbiotable.game_id), never on names;
- the league's club keys differ from roster slots (30-team leagues: AHL 30-59, slot - 2): only rights and contract
  status are compared, the club only for the "moved" count, and only for a 32-team roster (teams32.txt);
- a player the league itself had to release (a farm club past its 40-player room): counted and listed, not hidden;
- an empty or tiny league (the save made before the league was set up): fewer than 2,000 league players fails;
- a league that has played days (--simmed) signs and trades players: another NHL team's rights is "moved by the
  league", not lost; rights -1 or a missing player still fails.
"""
import argparse
import collections
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import gmc_template as gt  # noqa: E402

FARM_SLOTS = set(range(32, 62)) | {234, 235}


def where(b):
    """Where the roster has the player: nhl (on his rights' team), ahl, none (no club), other (any other club)."""
    team, rights = b["team"], b["proteam"]
    if team == rights:
        return "nhl"
    if team in FARM_SLOTS:
        return "ahl"
    return "none" if team < 0 else "other"


def check(save, db, meta, simmed=False):
    E = gt.load(db, meta)
    S = gt.load_save(save, meta)
    if not S.get("leagueplayerbiotable"):
        raise SystemExit(f"{save}: no league players (not a league save?)")
    league = {b["game_id"]: b for b in S["leagueplayerbiotable"]}
    counts = collections.Counter()
    examples = collections.defaultdict(list)
    for b in E["exhibitionplayerbiotable"]:
        if not 0 <= b["proteam"] < 32:
            continue
        kind = where(b)
        signed = "signed" if b["contractstatus"] == 0 else f"status {b['contractstatus']}"
        lb = league.get(b["game_id"])
        if lb is None:
            result = "missing"
        elif simmed and lb["proteam"] != b["proteam"] and 0 <= lb["proteam"] < 32:
            # days played: the league's own signings and trades (a released player signed by another team)
            result = "moved by the league"
        elif lb["proteam"] != b["proteam"]:
            # a farm club past its 40 players releases the rest (sub_82B3DFC8): no club, no rights
            result = "released (no club)" if kind == "ahl" and lb["team"] < 0 else "rights lost"
        elif lb["contractstatus"] != b["contractstatus"] and not (b["contractstatus"] < 0 and lb["contractstatus"] == 1):
            # an unsigned prospect with rights is the league's unsigned rookie (1); a player on a club's roster is
            # under contract (0) in a new league, signed or not in the roster
            result = "signed by the league" if kind == "ahl" and lb["contractstatus"] == 0 else "contract status changed"
        else:
            result = "kept"
        key = (kind, signed, result)
        counts[key] += 1
        if result != "kept" and len(examples[key]) < 5:
            examples[key].append(f"{b['firstname']} {b['lastname']} (rights {b['proteam']}, club {b['team']}"
                                 + ("" if lb is None else f"; league: club {lb['team']}, rights {lb['proteam']}, "
                                    f"status {lb['contractstatus']}") + ")")
    return len(league), counts, examples


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--save", required=True)
    ap.add_argument("--db", required=True)
    ap.add_argument("--meta", required=True)
    ap.add_argument("--out")
    ap.add_argument("--json")
    ap.add_argument("--simmed", action="store_true",
                    help="the league has played days: a player now another NHL team's was signed or traded by it")
    a = ap.parse_args()
    n, counts, examples = check(a.save, a.db, a.meta, a.simmed)
    lines = [f"league players: {n}", "roster players with an NHL team's rights, by where the roster has them:"]
    for key in sorted(counts):
        lines.append(f"  {key[0]:5} {key[1]:9} {key[2]:24} {counts[key]}")
        lines += [f"      e.g. {e}" for e in examples.get(key, [])]
    lost_ahl = sum(v for k, v in counts.items() if k[0] == "ahl" and k[2] in ("rights lost", "contract status changed"))
    released = sum(v for k, v in counts.items() if k[0] == "ahl" and k[2] == "released (no club)")
    ahl = sum(v for k, v in counts.items() if k[0] == "ahl")
    missing = sum(v for k, v in counts.items() if k[2] == "missing")
    none = sum(v for k, v in counts.items() if k[0] == "none")
    lost_none = sum(v for k, v in counts.items() if k[0] == "none" and k[2] in ("missing", "rights lost"))
    # Released players are the farm clubs' 40-player room (a few); more than 2% of the AHL's players is not that.
    ok = n >= 2000 and lost_ahl == 0 and released * 50 <= ahl and lost_none <= max(2, none // 50)
    lines.append(f"AHL clubs' players who lost their NHL rights or contract on their club: {lost_ahl}; released past "
                 f"a farm club's 40: {released} of {ahl}; players with rights and no club missing or without rights: "
                 f"{lost_none} of {none}; all players with rights not in the league: {missing}")
    lines.append("PASS" if ok else "FAIL")
    text = "\n".join(lines)
    print(text)
    if a.out:
        pathlib.Path(a.out).write_text(text + "\n", encoding="utf-8")
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"league_players": n, "ahl_changed": lost_ahl, "missing": missing,
                                                    "prospects_lost": lost_none,
                                                    "counts": {"|".join(k): v for k, v in counts.items()}, "pass": ok},
                                                   indent=1), encoding="utf-8")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
