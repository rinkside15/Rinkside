"""Checks the game's own load of an updated built-in roster (tools/content/roster_update.py): tools/tests/test_roster_update.ps1.

verify_roster_update.py <puckpeak repo> <nhlng.db> <current.db> [<loaded.db> <save>]
  nhlng.db    the roster pack's database the game booted with (<game>/_mods/db/nhlng.db)
  current.db  the game's roster in memory after boot (NHL_ROSTER_UPGRADE_DUMP)
  loaded.db   the game's roster after a profile's sign-in loaded <save> (NHL_ROSTER_UPGRADE_DUMP), optional
Every roster table the game holds has the database's rows (as sets: the game re-sorts the roster entries and
tidies free agents on any load; the growth fields it works out again), the room a roster save of this game has (so the players' own saves keep
loading), and the players new to the roster are there; the loaded save's players and teams are the save's.
Prints ok / FAIL lines, exits 1 on a failure.
"""
import collections
import pathlib
import sys

sys.path.insert(0, sys.argv[1])
from legacy_roster import tdb  # noqa: E402

SECTION = 2456936  # the game's roster in memory (a roster save = 0x2C + this + 4)


def load(p):
    f = tdb.RosterFile.__new__(tdb.RosterFile)
    f._parse_db(pathlib.Path(p).read_bytes())  # raises on any header / table CRC mismatch
    return f


# the growth a player's ratings table holds: the game works it out again at boot (from potential and age), on the
# shipped roster as well (a boot on it shows the same), so those fields are left out of the comparison
DERIVED = ("growthletter", "growthspeed", "growthtier")


def rows(T, skip=()):
    if not skip:
        return collections.Counter(T.record_bytes(i) for i in range(T.cur_rec))
    keep = [f for f in T.fields if f not in {T.alias.get(n, n) for n in skip}]
    return collections.Counter(tuple(T.get(i, f) for f in keep) for i in range(T.cur_rec))


fails = []


def ok(c, what):
    print(("ok   " if c else "FAIL ") + what)
    if not c:
        fails.append(what)


db, cur = load(sys.argv[2]), load(sys.argv[3])
ok(len(pathlib.Path(sys.argv[3]).read_bytes()) == SECTION, f"the game's roster is {SECTION} bytes (roster saves keep loading)")
for tag in cur.order:
    a, b = db.tables[tag], cur.tables[tag]
    skip = DERIVED if tag in ("yvSd", "yuHm") else ()
    same = rows(a, skip) == rows(b, skip)
    if tag == "QEoV":  # the game tidies the free-agent list: the same players, once each
        same = set(rows(a)) == set(rows(b))
    ok(same, f"{tag} ({b.real_name}): the game holds the database's {a.cur_rec} rows (has {b.cur_rec}, room {b.max_rec})")

P = cur.tables["cPbu"]
names = {P.get(i, "game_id"): (P.get(i, "firstname"), P.get(i, "lastname"), P.get(i, "team")) for i in range(P.cur_rec)}
ok(not any(names[g][1] for g in names if 16000 <= g < 16180), "no Create Player record (16000-16179) holds a player")
U, C = cur.tables["ulGe"], cur.tables["caBZ"]
link = {C.get(i, "qEfv"): C.get(i, "qFky") for i in range(C.cur_rec)}
on = collections.defaultdict(set)
for i in range(U.cur_rec):
    on[link.get(U.get(i, "TWSX"))].add(U.get(i, "team"))
ok(None not in on, "every roster entry names a player")
for first, last in (("Cayden", "Lindstrom"), ("Michael", "Hage"), ("Gavin", "McKenna"), ("Cole", "Reschny")):
    g = next((g for g, n in names.items() if n[:2] == (first, last)), None)
    if g is None and last == "McKenna":
        continue  # not every update has him
    ok(g is not None and g < 16000, f"{first} {last}: game id {g}, on teams {sorted(on.get(g, ()))}")

if len(sys.argv) > 5:
    loaded, save = load(sys.argv[4]), tdb.RosterFile(data=pathlib.Path(sys.argv[5]).read_bytes())
    for tag in ("cPbu", "yvSd", "yuHm", "ulGe"):
        ok(rows(loaded.tables[tag]) == rows(save.tables[tag]), f"loaded save: {tag} is the save's")

print("all passed" if not fails else f"{len(fails)} checks failed")
sys.exit(1 if fails else 0)
