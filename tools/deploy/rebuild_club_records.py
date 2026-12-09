#!/usr/bin/env python3
"""Rebuild every Blaze club's record (clubs.wins/losses/otl and its last game) from the real club
games only.

Until fix/eashl-lobby-stats, Blaze also put a W or L on two clubs' records for any EASHL game (a Team
Play lobby with Club Rules on, Drop-In) whose sides were mostly members of two different clubs, so
clubs showed a W-L without ever playing a club game. Only a club game (its report's OSDKClubReport)
is posted to the match server (/api/server/club-game -> matchserver.db eashl_games, since the same
day club results began, 2026-10-26), so that table is the list of the real ones: each club's record
is counted again from it (a win for the higher score; the loser's game an OTL when it went to
overtime or a shootout, else an L, as Clubs.NoteGameReport counts them).

Deploy the fixed Blaze first, or the old one keeps adding Team Play results.

Dry run (prints each club whose record changes):
    sudo python3 rebuild_club_records.py --match-db /opt/nhl/match/matchserver.db
Write it (one transaction):
    sudo python3 rebuild_club_records.py --match-db /opt/nhl/match/matchserver.db --apply
Blaze's database is reached with psql: --psql "sudo -u postgres psql -d rinkside" (default) or any
command line that ends in a psql connected to it.
"""
import argparse
import shlex
import sqlite3
import subprocess
import sys

SEP = "\x1f"


def psql(cmd, sql, rows=False):
    args = shlex.split(cmd) + ["-v", "ON_ERROR_STOP=1", "-qtA", "-F", SEP]
    r = subprocess.run(args, input=sql, capture_output=True, text=True, encoding="utf-8")
    if r.returncode:
        sys.exit(f"psql failed: {r.stderr.strip()}")
    if rows:
        return [line.split(SEP) for line in r.stdout.splitlines() if line]
    return r.stdout


def lit(s):
    return "'" + str(s).replace("'", "''") + "'"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--match-db", required=True, help="the match server's matchserver.db")
    ap.add_argument("--psql", default="sudo -u postgres psql -d rinkside", help="psql command for Blaze's database")
    ap.add_argument("--apply", action="store_true", help="write the rebuilt records (default: dry run)")
    a = ap.parse_args()

    # The real club games, oldest first.
    db = sqlite3.connect(f"file:{a.match_db}?mode=ro", uri=True)
    games = db.execute("SELECT home_id, home_name, home_score, away_id, away_name, away_score, overtime, created "
                       "FROM eashl_games ORDER BY created, id").fetchall()
    rebuilt = {}  # club id -> [wins, losses, otl, last (time, result, oppo id, oppo name)]
    for hid, hname, hs, aid, aname, as_, overtime, created in games:
        for cid, gf, ga, oid, oname in ((hid, hs, as_, aid, aname), (aid, as_, hs, hid, hname)):
            r = rebuilt.setdefault(int(cid), [0, 0, 0, None])
            result = "W" if gf > ga else "OTL" if overtime else "L"
            r[{"W": 0, "L": 1, "OTL": 2}[result]] += 1
            r[3] = (int(created), result, int(oid), oname or "")
    print(f"{len(games)} club games in {a.match_db}, {len(rebuilt)} clubs played one")

    clubs = psql(a.psql, "SELECT club_id, name, wins, losses, otl FROM clubs ORDER BY club_id;", rows=True)
    changes = []
    for cid, name, w, l, o in clubs:
        cid = int(cid)
        now = (int(w), int(l), int(o))
        r = rebuilt.get(cid, [0, 0, 0, None])
        if now != tuple(r[:3]):
            changes.append((cid, name, now, r))
    for cid, name, now, r in changes:
        print(f"  club {cid} {name!r}: {now[0]}-{now[1]}-{now[2]} -> {r[0]}-{r[1]}-{r[2]}")
    print(f"{len(changes)} of {len(clubs)} clubs change"
          + ("" if a.apply or not changes else " (dry run: --apply writes them)"))
    if not a.apply or not changes:
        return

    sql = ["BEGIN;"]
    for cid, _, _, (w, l, o, last) in changes:
        t, res, oid, oname = last or (0, "", 0, "")
        sql.append(f"UPDATE clubs SET wins = {w}, losses = {l}, otl = {o}, last_game_time = {t}, "
                   f"last_result = {lit(res)}, last_oppo = {oid}, last_oppo_name = {lit(oname)} WHERE club_id = {cid};")
    sql.append("COMMIT;")
    psql(a.psql, "\n".join(sql))
    print(f"written: {len(changes)} clubs")


if __name__ == "__main__":
    main()
