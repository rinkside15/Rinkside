"""Give the shipped roster's NHL players the attribute ratings of a community roster save, and the overalls
those ratings make; nothing else of the roster changes.

The shipped roster (<game>/_mods/db/nhlng.db, the 2026-27 update of tools/roster_update.py) keeps its
rosters, lines, contracts, bios, potential, growth, traits and player types. For every player on an NHL
club (roster slots 0-31: the 32 teams, Utah in Arizona's slot, Seattle and Vegas in the All-Star slots) that
the community roster has (`roster_sysdata.match_people`: full name and birthday first), his attribute
ratings (every c_ field of the skater table yvSd / goalie table yuHm but the overall and potential) become
the community roster's. The overall is then worked out from the new ratings with the formula the shipped
roster's own overalls follow (least squares per position and player style, as `roster_sysdata.overalls`;
the shipped overalls fit it within 0.1 on average). The community roster's stored overalls are not used:
they are stale (its ratings were edited, its overalls mostly not).

A player whose overall would drop by --hold (default 5) or more keeps his ratings until approved: he is
listed in the report, and goes through on a later run with --approve <his game id> (repeatable, or a file
of ids with --approve-file) or --approve-all. AHL, European and junior players, free agents and players the
community roster does not have keep everything.

    python tools/roster_ratings.py --game "<...>/game" --puckpeak <puckpeak-nhl-legacy-rosters repo>
        --save <community SYS-DATA> --report out/roster-ratings [--hold 5] [--approve 1234 ...] [--dry-run]

reads and writes <game>/_mods/db/nhlng.db; <report>/changes.csv lists every NHL player (applied, held,
same, not found) and <report>/held.md the players waiting for approval.
"""
import argparse
import collections
import csv
import hashlib
import pathlib

import roster_default
import roster_gear
import roster_sysdata

NHL_SLOTS = 32
SHOWN = 36  # the game shows a stored rating + 36 (stored 0-63 = 36-99)
TABLES = ("yvSd", "yuHm")  # skater, goalie ratings


def attributes(T):
    return [k for k in T.alias if k.startswith("c_") and k not in ("c_overall", "c_potential")]


def nhl_players(R):
    """player id -> (roster slot, team id) for every player on an NHL club."""
    C, U = R["caBZ"], R["ulGe"]
    link = {C.get(i, "qEfv"): C.get(i, "qFky") for i in range(C.cur_rec)}
    return {link[U.get(i, "TWSX")]: U.get(i, "BSXd") for i in range(U.cur_rec)
            if U.get(i, "BSXd") < NHL_SLOTS and U.get(i, "TWSX") in link}


class Overall:
    """The overall a skater's / goalie's ratings make, fitted on a roster whose overalls are the game's."""

    def __init__(self, R):
        import numpy as np
        self.np, self.fits, self.names = np, {}, {}
        pos = {R["cPbu"].get(i, "game_id"): R["cPbu"].get(i, "position") for i in range(R["cPbu"].cur_rec)}
        for tag in TABLES:
            T = R[tag]
            names = self.names[tag] = attributes(T)
            groups = collections.defaultdict(list)
            for i in range(T.cur_rec):
                if T.get(i, "c_overall") > 0:
                    p = pos.get(T.get(i, "game_id"))
                    for key in ((p, T.get(i, "playerstyle")), (p, None), (None, None)):
                        groups[key].append(i)
            for key, rows in groups.items():
                if len(rows) >= 3 * len(names):
                    X = np.array([self._vec(T, i, names) for i in rows], float)
                    y = np.array([T.get(i, "c_overall") for i in rows], float)
                    self.fits[(tag,) + key] = np.linalg.lstsq(X, y, rcond=None)[0]

    @staticmethod
    def _vec(T, i, names):
        return [T.get(i, T.alias[n]) for n in names] + [1]

    def __call__(self, tag, T, i, position):
        style = T.get(i, "playerstyle")
        w = next(self.fits[k] for k in ((tag, position, style), (tag, position, None), (tag, None, None))
                 if k in self.fits)
        v = float(self.np.array(self._vec(T, i, self.names[tag]), float) @ w)
        return int(min(max(round(v), 0), 63))


def update(tdb, live_db, save_bytes, hold=5, approved=(), log=print):
    """(new db bytes, rows for the report). `approved`: game ids that go through whatever their drop."""
    R = roster_default.parse_db(tdb, live_db)
    S = tdb.RosterFile(data=save_bytes)
    for tag in TABLES:
        if (R[tag].field_defs, R[tag].rec_len) != (S[tag].field_defs, S[tag].rec_len):
            raise SystemExit(f"table {tag}: the save's fields differ from the shipped roster's")
    overall = Overall(R)  # learnt before anything changes
    approved = set(approved)
    nhl = nhl_players(R)
    SP = S["cPbu"]
    same = roster_sysdata.match_people(roster_gear.people(R), roster_gear.people(S), sorted(nhl),
                                       current={SP.get(i, "game_id") for i in range(SP.cur_rec) if SP.get(i, "team") > 0})
    P = R["cPbu"]
    prow = {P.get(i, "game_id"): i for i in range(P.cur_rec)}
    srow_p = {SP.get(i, "game_id"): i for i in range(SP.cur_rec)}
    rows = {tag: ({R[tag].get(i, "game_id"): i for i in range(R[tag].cur_rec)},
                  {S[tag].get(i, "game_id"): i for i in range(S[tag].cur_rec)}) for tag in TABLES}
    abbr = {}
    if "ttOk" in R.tables:
        T = R["ttOk"]
        abbr = {i: roster_gear.plain(T.get(i, "abbrname")).upper() for i in range(T.cur_rec)}

    report, counts = [], collections.Counter()
    for g in sorted(nhl, key=lambda g: (nhl[g], g)):
        p = prow[g]
        name = f"{roster_gear.plain(P.get(p, 'firstname')).title()} {roster_gear.plain(P.get(p, 'lastname')).title()}"
        position = P.get(p, "position")
        entry = {"game_id": g, "player": name, "slot": nhl[g], "team": abbr.get(nhl[g], str(nhl[g]))}
        h = same.get(g)
        tag = next((t for t in TABLES if g in rows[t][0]), None)
        if h is None or tag is None or h not in rows[tag][1]:
            entry.update(status="not in the save")
            counts[entry["status"]] += 1
            report.append(entry)
            continue
        T, ST = R[tag], S[tag]
        i, j = rows[tag][0][g], rows[tag][1][h]
        before = T.get(i, "c_overall")
        old = {n: T.get(i, T.alias[n]) for n in attributes(T)}
        for n in attributes(T):
            T.set(i, T.alias[n], ST.get(j, ST.alias[n]))
        after = overall(tag, T, i, position)
        entry.update(now=before + SHOWN, save=after + SHOWN, change=after - before,
                     save_stored=ST.get(j, "c_overall") + SHOWN,
                     save_name=f"{roster_gear.plain(SP.get(srow_p[h], 'firstname')).title()} "
                               f"{roster_gear.plain(SP.get(srow_p[h], 'lastname')).title()}")
        if old == {n: T.get(i, T.alias[n]) for n in attributes(T)}:
            entry["status"] = "same ratings"
        elif after - before <= -hold and g not in approved:
            for n, v in old.items():  # held: his ratings stay until approved
                T.set(i, T.alias[n], v)
            entry["status"] = "held"
        else:
            T.set(i, "c_overall", after)
            entry["status"] = "approved" if after - before <= -hold else "applied"
        counts[entry["status"]] += 1
        report.append(entry)
    log(f"{len(nhl)} NHL players: " + ", ".join(f"{n} {k}" for k, n in sorted(counts.items())))
    out = R.build_db()
    roster_default.parse_db(tdb, out)  # re-read: every CRC must hold
    return out, report


def write_report(folder, report, hold):
    folder.mkdir(parents=True, exist_ok=True)
    fields = ["status", "game_id", "player", "team", "slot", "now", "save", "change", "save_stored", "save_name"]
    with open(folder / "changes.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fields, extrasaction="ignore")
        w.writeheader()
        w.writerows(sorted(report, key=lambda e: (e["status"], e.get("change", 0), e["player"])))
    held = sorted((e for e in report if e["status"] == "held"), key=lambda e: (e["change"], e["player"]))
    lines = [f"# Held: overall would drop by {hold} or more ({len(held)} players)", "",
             "Approve with `--approve <game id>` (or `--approve-all`).", "",
             "| Game id | Player | Team | Now | SYS-DATA | Change |", "|---|---|---|---|---|---|"]
    lines += [f"| {e['game_id']} | {e['player']} | {e['team']} | {e['now']} | {e['save']} | {e['change']} |" for e in held]
    (folder / "held.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return held


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the game folder (its _mods holds the shipped roster)")
    ap.add_argument("--puckpeak", required=True, help="the Puck Peak roster updater repo (table code)")
    ap.add_argument("--save", required=True, help="the community roster save (SYS-DATA or Xbox RosterFile)")
    ap.add_argument("--report", required=True, help="folder for changes.csv and held.md")
    ap.add_argument("--hold", type=int, default=5, help="hold players whose overall drops by this much or more")
    ap.add_argument("--approve", type=int, action="append", default=[], help="a held player's game id to apply")
    ap.add_argument("--approve-file", help="a file of game ids to apply (one per line, # comments)")
    ap.add_argument("--approve-all", action="store_true", help="apply every held player too")
    ap.add_argument("--dry-run", action="store_true", help="only write the report")
    args = ap.parse_args()
    target = pathlib.Path(args.game) / "_mods" / "db" / "nhlng.db"
    tdb = roster_default.load_puckpeak(args.puckpeak)[3]
    approved = set(args.approve)
    if args.approve_file:
        for line in pathlib.Path(args.approve_file).read_text().splitlines():
            line = line.split("#")[0].strip()
            if line:
                approved.add(int(line.split()[0]))
    hold = 10 ** 6 if args.approve_all else args.hold
    out, report = update(tdb, target.read_bytes(), pathlib.Path(args.save).read_bytes(), hold, approved)
    held = write_report(pathlib.Path(args.report), report, args.hold)
    print(f"{len(held)} players held (overall down {args.hold}+): {pathlib.Path(args.report) / 'held.md'}")
    if not args.dry_run:
        target.write_bytes(out)
        print(f"wrote {target} ({len(out)} bytes, sha256 {hashlib.sha256(out).hexdigest()[:16]})")


if __name__ == "__main__":
    main()
