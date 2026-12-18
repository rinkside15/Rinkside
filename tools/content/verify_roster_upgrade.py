"""Checks a roster save the game upgraded at boot (offline/rosters/roster_upgrade.h): tools/tests/test_old_roster_upgrade.ps1.

verify_roster_upgrade.py <puckpeak repo> <old.db> <upgraded.db> <loaded.db> <current.db> (the NHL_ROSTER_UPGRADE_DUMP
files): the upgraded roster is on the game's layout and room with its CRCs, holds the 32-team calendars, keeps every
row of the player's other tables except what the 32-team fit changes, signs Seattle's and Vegas's players, fills
Coachella Valley and Henderson (2 G, 7 D, 11 F; a roster that had them keeps its own), and the game's load keeps it (37 of 39 tables as written: the
game re-sorts the roster entries and tidies free agents on any load). Prints ok / FAIL lines, exits 1 on a failure.
"""
import collections
import sys

sys.path.insert(0, sys.argv[1])
from legacy_roster import tdb
from legacy_roster.roster import Roster
from legacy_roster.schema_names import TABLES


def load(p):
    f = tdb.RosterFile.__new__(tdb.RosterFile)
    f._parse_db(open(p, 'rb').read())          # raises on any header / table CRC mismatch
    return f


old, up, loaded, cur = (load(p) for p in sys.argv[2:6])
fails = []
ok = lambda c, what: print(("ok   " if c else "FAIL ") + what) or (c or fails.append(what))

ok(up.build_db() == open(sys.argv[3], 'rb').read()[:len(up.build_db())], "upgraded: CRC chain as the game's format builds it")
ok(len(open(sys.argv[3], 'rb').read()) == len(open(sys.argv[5], 'rb').read()), "upgraded: the size of the game's roster")
ok(up.order == cur.order, "upgraded: the game's tables, in its order")
lay = all({k: (f.offset, f.bits) for k, f in up.tables[t].fields.items()} ==
          {k: (f.offset, f.bits) for k, f in cur.tables[t].fields.items()} and up.tables[t].max_rec == cur.tables[t].max_rec
          for t in up.order)
ok(lay, "upgraded: every table on the game's layout and room")

CAL = {"Iwiq", "ihmS", "byED", "AJKN"}
for t in CAL:
    ok(up.tables[t].rows() == cur.tables[t].rows(), f"{TABLES.get(t, t)}: the game's 32-team calendar")

# every other table: the player's rows, except what the 32-team fit changes
O, U = Roster(old), Roster(up)
moved_entries = {i for i in range(U.U.cur_rec) if U.U.get(i, 'BSXd') in (234, 235)}
team_pids = set()
for t in (30, 31, 234, 235):
    for e, p, *_ in U.team_roster(t):
        if p is not None:
            team_pids.add(U.P.get(p, 'zIBw'))
FIT_BIO = {"WBbd", "QwoG", "GDhI", "dhKk", "DVoL", "BSXd"}
for t in old.order:
    if t in CAL:
        continue
    a, b = old.tables[t], up.tables[t]
    diffs = collections.Counter()
    rows = 0
    for i in range(a.cur_rec):
        ra, rb = a.row(i), b.row(i) if i < b.cur_rec else {}
        for k, v in ra.items():
            if rb.get(k) == v:
                continue
            if t == "cPbu" and k in FIT_BIO and ra['zIBw'] in team_pids:
                continue                                   # Seattle's / Vegas's / farm players signed
            if t == "ulGe" and i in moved_entries:
                continue                                   # moved to a farm club, lines given
            if t == "ttOk" and (i in (234, 235) or (k in ("uTwO", "KMGC") and i < 62) or (k == "TxsC" and i in (30, 31))):
                continue                                   # divisions, the farm clubs' team rows
            if t == "QEoV":
                continue                                   # free agents who went to a farm club
            diffs[k] += 1
            rows += 1
    if t == "QEoV":
        ok(b.cur_rec <= a.cur_rec, f"{TABLES.get(t, t)}: {a.cur_rec} -> {b.cur_rec} free agents")
        continue
    ok(not diffs, f"{TABLES.get(t, t)}: the player's {a.cur_rec} rows kept" + (f" (changed: {dict(diffs)})" if diffs else ""))

for t in (30, 31, 234, 235):
    ros = [p for _e, p, *_ in U.team_roster(t) if p is not None]
    kinds = collections.Counter("G" if U.P.get(p, 'aljv') == 4 else "D" if U.P.get(p, 'aljv') == 3 else "F" for p in ros)
    nhl = t if t < 32 else {234: 30, 235: 31}[t]
    rights = all(U.P.get(p, 'WBbd') == nhl + 1 for p in ros)
    had = sorted(O.P.get(p, 'zIBw') for _e, p, *_ in O.team_roster(t) if p is not None)
    if t >= 234 and had:   # the roster had this farm club already: its players kept, the ones without rights signed
        old_rights = {O.P.get(p, 'zIBw'): O.P.get(p, 'WBbd') for _e, p, *_ in O.team_roster(t) if p is not None}
        signed = all(U.P.get(p, 'WBbd') == (old_rights[U.P.get(p, 'zIBw')] or nhl + 1) for p in ros)
        good = signed and sorted(U.P.get(p, 'zIBw') for p in ros) == had
        unsigned = sum(1 for v in old_rights.values() if not v)
        ok(good, f"{U.team_name(t)}: the roster's own {len(ros)} players kept, {unsigned} without rights now "
                 f"{U.team_name(nhl)}'s, the others' rights as they were")
        continue
    good = rights and (t < 32 or (kinds['G'] == 2 and kinds['D'] == 7 and kinds['F'] == 11))
    ok(good, f"{U.team_name(t)}: {len(ros)} players {dict(kinds)}, all with {U.team_name(nhl)}'s rights")
    if t >= 234:
        xw = [U.U.get(e, 'XWot') for e, *_ in U.team_roster(t)]
        ok(xw == [t * 40 + k for k in range(len(xw))], f"{U.team_name(t)}: roster entry ids {t}*40+0..")
for s in range(32, 62):
    n = len([p for _e, p, *_ in U.team_roster(s) if p is not None])
    if n < min(20, len([p for _e, p, *_ in O.team_roster(s) if p is not None])):
        ok(False, f"{U.team_name(s)} gave too many: {n} left")

# the game's load leaves the roster as it was written
same = [t for t in up.order if up.tables[t].rows() == loaded.tables[t].rows()]
diff = [TABLES.get(t, t) for t in up.order if t not in same]
ok(set(diff) <= {"exhibitionrostertable", "exhibitionfreeagents"},
   f"loaded by the game: {len(same)}/{len(up.order)} tables as upgraded" + (f" (differ: {diff})" if diff else ""))
print("all passed" if not fails else f"{len(fails)} checks failed")
sys.exit(1 if fails else 0)
